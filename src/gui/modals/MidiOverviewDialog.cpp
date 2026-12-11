/*
 * MidiOverviewDialog.cpp - Custom (PtH-LMMS): overview of all MIDI and CC connections of the project
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "MidiOverviewDialog.h"

#include <QDialogButtonBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "Controller.h"
#include "ControllerConnection.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClient.h"
#include "MidiController.h"
#include "MidiPort.h"
#include "MidiPortMenu.h"
#include "MidiTriggerDialog.h"
#include "MidiTriggerMap.h"
#include "PatternStore.h"
#include "Song.h"
#include "embed.h"

namespace lmms::gui
{

QPointer<MidiOverviewDialog> MidiOverviewDialog::s_instance;

namespace
{

enum Column { ColName, ColKind, ColDevice, ColChannel, ColDetail, ColCount };
enum class RowKind { None, Track, Connection, Trigger };
constexpr int KindRole = Qt::UserRole;
constexpr int DataRole = Qt::UserRole + 1;

bool isRawClient()
{
	MidiClient* client = Engine::audioEngine()->midiClient();
	return client == nullptr || client->isRaw();
}

QString devicesOf(const MidiPort::Map& ports)
{
	if (isRawClient()) { return MidiOverviewDialog::tr("alle (Raw-MIDI)"); }
	QStringList on;
	for (auto it = ports.constBegin(); it != ports.constEnd(); ++it)
	{
		if (it.value()) { on << it.key(); }
	}
	return on.isEmpty() ? MidiOverviewDialog::tr("\xe2\x80\x93 kein Ger\xc3\xa4t \xe2\x80\x93") : on.join(", ");
}

QString channelText(int channel)
{
	return channel <= 0 ? MidiOverviewDialog::tr("Alle") : QString::number(channel);
}

QString controllerTypeName(const Controller* controller)
{
	switch (controller->type())
	{
		case Controller::ControllerType::Midi: return MidiOverviewDialog::tr("MIDI-CC");
		case Controller::ControllerType::Lfo: return MidiOverviewDialog::tr("LFO");
		case Controller::ControllerType::Peak: return MidiOverviewDialog::tr("Peak");
		default: return MidiOverviewDialog::tr("Controller");
	}
}

ControllerConnection* liveConnection(quintptr ptr)
{
	const auto& all = ControllerConnection::connections();
	const auto it = std::ranges::find_if(all, [ptr](ControllerConnection* c) { return reinterpret_cast<quintptr>(c) == ptr; });
	return it == all.end() ? nullptr : *it;
}

QTreeWidgetItem* addGroup(QTreeWidget* tree, const QString& title)
{
	auto group = new QTreeWidgetItem(tree);
	group->setText(ColName, title);
	QFont f = group->font(ColName);
	f.setBold(true);
	group->setFont(ColName, f);
	group->setFirstColumnSpanned(true);
	group->setFlags(Qt::ItemIsEnabled);
	group->setExpanded(true);
	return group;
}

} // namespace




void MidiOverviewDialog::showDialog(QWidget* parent)
{
	if (!s_instance)
	{
		s_instance = new MidiOverviewDialog(parent);
		s_instance->setAttribute(Qt::WA_DeleteOnClose);
	}
	s_instance->rebuild();
	s_instance->show();
	s_instance->raise();
	s_instance->activateWindow();
}




MidiOverviewDialog::MidiOverviewDialog(QWidget* parent) :
	QDialog(parent)
{
	setWindowTitle(tr("MIDI-\xc3\x9c" "bersicht"));
	setWindowIcon(embed::getIconPixmap("midi_tab"));
	resize(980, 520);

	auto layout = new QVBoxLayout(this);
	m_summary = new QLabel(this);
	m_summary->setWordWrap(true);
	layout->addWidget(m_summary);

	m_tree = new QTreeWidget(this);
	m_tree->setColumnCount(ColCount);
	m_tree->setHeaderLabels({tr("Spur / Ziel"), tr("Art"), tr("Ger\xc3\xa4t(e)"), tr("Kanal"), tr("CC / Details")});
	m_tree->setRootIsDecorated(true);
	m_tree->setAlternatingRowColors(true);
	m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
	m_tree->header()->setStretchLastSection(true);
	m_tree->setColumnWidth(ColName, 330);
	m_tree->setColumnWidth(ColKind, 120);
	m_tree->setColumnWidth(ColDevice, 260);
	m_tree->setColumnWidth(ColChannel, 60);
	layout->addWidget(m_tree, 1);

	auto buttonRow = new QHBoxLayout;
	m_editButton = new QPushButton(embed::getIconPixmap("controller"), tr("Trigger bearbeiten\xe2\x80\xa6"), this);
	m_removeButton = new QPushButton(embed::getIconPixmap("cancel"), tr("Verbindung entfernen"), this);
	auto refresh = new QPushButton(embed::getIconPixmap("reload"), tr("Aktualisieren"), this);
	buttonRow->addWidget(m_editButton);
	buttonRow->addWidget(m_removeButton);
	buttonRow->addStretch(1);
	if (MidiClient* client = Engine::audioEngine()->midiClient(); client && client->canRescanDevices())
	{
		auto rescan = new QPushButton(embed::getIconPixmap("reload"), tr("MIDI-Ger\xc3\xa4te neu einlesen"), this);
		connect(rescan, &QPushButton::clicked, this, [this] {
			MidiPortMenu::rescanDevices();
			scheduleRebuild();
		});
		buttonRow->addWidget(rescan);
	}
	buttonRow->addWidget(refresh);
	auto close = new QPushButton(tr("Schlie\xc3\x9f" "en"), this);
	buttonRow->addWidget(close);
	layout->addLayout(buttonRow);

	connect(close, &QPushButton::clicked, this, &QDialog::close);
	connect(refresh, &QPushButton::clicked, this, &MidiOverviewDialog::rebuild);
	connect(m_removeButton, &QPushButton::clicked, this, &MidiOverviewDialog::removeSelected);
	connect(m_editButton, &QPushButton::clicked, this, &MidiOverviewDialog::editSelected);
	connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &MidiOverviewDialog::updateButtons);
	connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
		if (static_cast<RowKind>(item->data(0, KindRole).toInt()) == RowKind::Trigger) { editSelected(); }
	});
	connect(MidiTriggerMap::instance(), &MidiTriggerMap::entriesChanged, this, &MidiOverviewDialog::scheduleRebuild);
	connect(Engine::getSong(), &Song::projectLoaded, this, &MidiOverviewDialog::scheduleRebuild);
	updateButtons();
}




void MidiOverviewDialog::changeEvent(QEvent* event)
{
	// coming back to the window (after changing something in LMMS) shows the current state
	if (event->type() == QEvent::ActivationChange && isActiveWindow()) { scheduleRebuild(); }
	QDialog::changeEvent(event);
}




void MidiOverviewDialog::scheduleRebuild()
{
	if (m_rebuildPending) { return; }
	m_rebuildPending = true;
	QTimer::singleShot(0, this, [this] {
		m_rebuildPending = false;
		rebuild();
	});
}




void MidiOverviewDialog::rebuild()
{
	// keep the selection across a rebuild
	QVariant selKind, selData;
	if (const auto sel = m_tree->selectedItems(); !sel.isEmpty())
	{
		selKind = sel.first()->data(0, KindRole);
		selData = sel.first()->data(0, DataRole);
	}
	m_tree->clear();
	QTreeWidgetItem* reselect = nullptr;
	const auto remember = [&](QTreeWidgetItem* item) {
		if (selKind.isValid() && item->data(0, KindRole) == selKind && item->data(0, DataRole) == selData)
		{
			reselect = item;
		}
	};

	// --- instrument tracks: MIDI in / out --------------------------------------------------------------------
	auto tracksGroup = addGroup(m_tree, tr("Spuren \xe2\x80\x93 MIDI-Eingang / -Ausgang"));
	int inCount = 0, outCount = 0;
	const auto addTracks = [&](const TrackContainer::TrackList& tracks, const QString& suffix) {
		for (Track* track : tracks)
		{
			auto instrument = dynamic_cast<InstrumentTrack*>(track);
			if (!instrument) { continue; }
			MidiPort* port = instrument->midiPort();
			const bool in = port->isInputEnabled();
			const bool out = port->isOutputEnabled();
			if (!in && !out) { continue; }

			auto item = new QTreeWidgetItem(tracksGroup);
			item->setText(ColName, instrument->name() + suffix);
			item->setData(0, KindRole, static_cast<int>(RowKind::Track));
			item->setData(0, DataRole, instrument->name() + suffix);
			item->setIcon(ColName, embed::getIconPixmap("instrument_track"));
			if (in)
			{
				++inCount;
				auto row = new QTreeWidgetItem(item);
				row->setText(ColKind, tr("Eingang"));
				row->setText(ColDevice, devicesOf(port->readablePorts()));
				row->setText(ColChannel, channelText(port->inputChannel()));
				QStringList details;
				if (port->fixedInputVelocity() >= 0) { details << tr("feste Velocity %1").arg(port->fixedInputVelocity()); }
				row->setText(ColDetail, details.join(", "));
				row->setFlags(Qt::ItemIsEnabled);
			}
			if (out)
			{
				++outCount;
				auto row = new QTreeWidgetItem(item);
				row->setText(ColKind, tr("Ausgang"));
				row->setText(ColDevice, devicesOf(port->writablePorts()));
				row->setText(ColChannel, channelText(port->outputChannel()));
				QStringList details;
				details << tr("Programm %1").arg(port->outputProgram());
				if (port->fixedOutputNote() >= 0) { details << tr("feste Note %1").arg(port->fixedOutputNote()); }
				if (port->fixedOutputVelocity() >= 0) { details << tr("feste Velocity %1").arg(port->fixedOutputVelocity()); }
				row->setText(ColDetail, details.join(", "));
				row->setFlags(Qt::ItemIsEnabled);
			}
			item->setText(ColKind, in && out ? tr("Ein + Aus") : in ? tr("Eingang") : tr("Ausgang"));
			item->setExpanded(true);
			remember(item);
		}
	};
	addTracks(Engine::getSong()->tracks(), QString());
	addTracks(Engine::patternStore()->tracks(), tr(" (Pattern)"));
	if (tracksGroup->childCount() == 0)
	{
		auto none = new QTreeWidgetItem(tracksGroup);
		none->setText(ColName, tr("Keine Spur empf\xc3\xa4ngt oder sendet MIDI."));
		none->setFlags(Qt::NoItemFlags);
	}

	// --- controller connections (CC -> knob etc.) ---------------------------------------------------------------
	auto connGroup = addGroup(m_tree, tr("Controller-Verbindungen (CC \xe2\x86\x92 Regler / Schalter)"));
	int ccCount = 0;
	for (ControllerConnection* c : ControllerConnection::connections())
	{
		Controller* controller = c->getController();
		if (controller == nullptr || controller->type() == Controller::ControllerType::Dummy) { continue; }
		AutomatableModel* target = c->targetModel();

		auto item = new QTreeWidgetItem(connGroup);
		item->setText(ColName, target ? target->fullDisplayName() : c->targetName());
		item->setText(ColKind, controllerTypeName(controller));
		item->setData(0, KindRole, static_cast<int>(RowKind::Connection));
		item->setData(0, DataRole, QVariant::fromValue(reinterpret_cast<quintptr>(c)));
		item->setIcon(ColName, embed::getIconPixmap("controller"));
		if (auto midi = dynamic_cast<MidiController*>(controller))
		{
			++ccCount;
			const MidiPort& port = midi->midiPort();
			item->setText(ColDevice, devicesOf(port.readablePorts()));
			item->setText(ColChannel, channelText(port.inputChannel()));
			item->setText(ColDetail, port.inputController() < 0 ? tr("CC \xe2\x80\x93") : tr("CC %1").arg(port.inputController()));
		}
		else
		{
			item->setText(ColDevice, QString());
			item->setText(ColDetail, controller->name());
		}
		remember(item);
	}
	if (connGroup->childCount() == 0)
	{
		auto none = new QTreeWidgetItem(connGroup);
		none->setText(ColName, tr("Keine Controller-Verbindungen (Rechtsklick auf einen Regler \xe2\x86\x92 "
			"\"Mit Controller verbinden\xe2\x80\xa6\")."));
		none->setFlags(Qt::NoItemFlags);
	}

	// --- MIDI triggers (CC pad toggles mute) ------------------------------------------------------------------
	auto trigGroup = addGroup(m_tree, tr("MIDI-/Tasten-Trigger (CC-Pad oder Taste schaltet Mute um)"));
	const auto triggers = MidiTriggerMap::instance()->entries();
	for (const auto& e : triggers)
	{
		auto item = new QTreeWidgetItem(trigGroup);
		item->setText(ColName, MidiTriggerMap::targetName(e.target));
		item->setText(ColKind, e.controller >= 0 ? tr("Trigger (0 = stumm, >0 = an)") : tr("Taste (Toggle)"));
		item->setText(ColDevice, e.device.isEmpty() ? tr("alle") : e.device);
		item->setText(ColChannel, channelText(e.channel));
		QStringList detail;
		if (e.controller >= 0) { detail << tr("CC %1").arg(e.controller); }
		if (e.key != 0) { detail << tr("Taste %1").arg(MidiTriggerMap::keyName(e.key)); }
		item->setText(ColDetail, detail.join(" \xc2\xb7 "));
		if (e.controller < 0) { item->setText(ColDevice, QString()); item->setText(ColChannel, QString()); }
		item->setData(0, KindRole, static_cast<int>(RowKind::Trigger));
		item->setData(0, DataRole, e.id);
		item->setIcon(ColName, embed::getIconPixmap("muted"));
		remember(item);
	}
	if (triggers.empty())
	{
		auto none = new QTreeWidgetItem(trigGroup);
		none->setText(ColName, tr("Keine MIDI-Trigger (Rechtsklick auf einen Mute-Schalter \xe2\x86\x92 "
			"\"Mit MIDI-Trigger verbinden\xe2\x80\xa6\")."));
		none->setFlags(Qt::NoItemFlags);
	}

	// --- CC used twice? -----------------------------------------------------------------------------------------
	QStringList clashes;
	{
		QMap<QString, int> used; // "channel/cc" -> count (channel 0 = any)
		for (ControllerConnection* c : ControllerConnection::connections())
		{
			if (auto midi = dynamic_cast<MidiController*>(c->getController()); midi && midi->midiPort().inputController() >= 0)
			{
				++used[QString("%1/%2").arg(midi->midiPort().inputChannel()).arg(midi->midiPort().inputController())];
			}
		}
		QMap<int, int> keys;
		for (const auto& e : triggers)
		{
			if (e.controller >= 0) { ++used[QString("%1/%2").arg(e.channel).arg(e.controller)]; }
			if (e.key != 0) { ++keys[e.key]; }
		}
		for (auto it = keys.constBegin(); it != keys.constEnd(); ++it)
		{
			if (it.value() > 1) { clashes << tr("Taste %1 (%2\xc3\x97)").arg(MidiTriggerMap::keyName(it.key())).arg(it.value()); }
		}
		for (auto it = used.constBegin(); it != used.constEnd(); ++it)
		{
			if (it.value() > 1)
			{
				const auto parts = it.key().split('/');
				clashes << tr("Kanal %1 CC %2 (%3\xc3\x97)").arg(channelText(parts[0].toInt()), parts[1]).arg(it.value());
			}
		}
	}

	QString summary = tr("%1 Spur(en) mit MIDI-Eingang, %2 mit MIDI-Ausgang \xc2\xb7 %3 MIDI-CC-Verbindung(en) \xc2\xb7 "
		"%4 MIDI-Trigger").arg(inCount).arg(outCount).arg(ccCount).arg(triggers.size());
	if (!clashes.isEmpty())
	{
		summary += "<br><span style='color:#ffb040'>" + tr("Mehrfach belegt: %1").arg(clashes.join(", ").toHtmlEscaped())
			+ "</span>";
	}
	m_summary->setText(summary);

	if (reselect) { m_tree->setCurrentItem(reselect); }
	updateButtons();
}




void MidiOverviewDialog::updateButtons()
{
	const auto sel = m_tree->selectedItems();
	const auto kind = sel.isEmpty() ? RowKind::None : static_cast<RowKind>(sel.first()->data(0, KindRole).toInt());
	m_removeButton->setEnabled(kind == RowKind::Connection || kind == RowKind::Trigger);
	m_removeButton->setText(kind == RowKind::Trigger ? tr("Trigger entfernen") : tr("Verbindung entfernen"));
	m_editButton->setEnabled(kind == RowKind::Trigger);
}




void MidiOverviewDialog::removeSelected()
{
	const auto sel = m_tree->selectedItems();
	if (sel.isEmpty()) { return; }
	QTreeWidgetItem* item = sel.first();
	const auto kind = static_cast<RowKind>(item->data(0, KindRole).toInt());

	if (kind == RowKind::Trigger)
	{
		MidiTriggerMap::instance()->removeEntry(item->data(0, DataRole).toInt());
	}
	else if (kind == RowKind::Connection)
	{
		ControllerConnection* c = liveConnection(item->data(0, DataRole).value<quintptr>());
		if (c == nullptr) { rebuild(); return; }
		if (QMessageBox::question(this, windowTitle(), tr("Controller-Verbindung von \"%1\" entfernen?")
				.arg(item->text(ColName))) != QMessageBox::Yes)
		{
			return;
		}
		AutomatableModel* target = c->targetModel();
		delete c;
		if (target) { target->setControllerConnection(nullptr); }
		Engine::getSong()->setModified();
	}
	scheduleRebuild();
}




void MidiOverviewDialog::editSelected()
{
	const auto sel = m_tree->selectedItems();
	if (sel.isEmpty() || static_cast<RowKind>(sel.first()->data(0, KindRole).toInt()) != RowKind::Trigger) { return; }
	const int id = sel.first()->data(0, DataRole).toInt();
	for (const auto& e : MidiTriggerMap::instance()->entries())
	{
		if (e.id == id && e.target) { MidiTriggerDialog::execFor(this, e.target); }
	}
	scheduleRebuild();
}


} // namespace lmms::gui
