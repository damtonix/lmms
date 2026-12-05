/*
 * MidiTriggerDialog.cpp - Custom (PtH-LMMS): assign / manage MIDI triggers (CC toggles for mute buttons)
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

#include "MidiTriggerDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include "AudioEngine.h"
#include "Controller.h"
#include "ControllerConnection.h"
#include "Engine.h"
#include "MidiClient.h"
#include "MidiTriggerMap.h"
#include "embed.h"

namespace lmms::gui
{

namespace
{

QSpinBox* makeChannelBox(QWidget* parent)
{
	auto box = new QSpinBox(parent);
	box->setRange(0, MidiChannelCount);
	box->setSpecialValueText(MidiTriggerDialog::tr("Alle"));
	box->setToolTip(MidiTriggerDialog::tr("MIDI-Kanal (Alle = jeder Kanal)"));
	return box;
}

QSpinBox* makeControllerBox(QWidget* parent)
{
	auto box = new QSpinBox(parent);
	box->setRange(0, MidiControllerCount - 1);
	box->setToolTip(MidiTriggerDialog::tr("CC-Nummer"));
	return box;
}

QString deviceOf(const QComboBox* combo)
{
	return combo->currentData().toString();
}

} // namespace




void MidiTriggerDialog::fillDeviceCombo(QComboBox* combo, const QString& current)
{
	const QSignalBlocker blocker(combo);
	combo->clear();
	combo->addItem(tr("Alle Ger\xc3\xa4te"), QString());
	QStringList ports;
	if (MidiClient* client = Engine::audioEngine()->midiClient(); client && !client->isRaw())
	{
		ports = client->readablePorts();
	}
	for (const auto& port : ports) { combo->addItem(port, port); }
	if (!current.isEmpty() && !ports.contains(current))
	{
		combo->addItem(tr("%1 (nicht verbunden)").arg(current), current);
	}
	combo->setCurrentIndex(std::max(0, combo->findData(current)));
}




MidiTriggerDialog::MidiTriggerDialog(QWidget* parent, BoolModel* target) :
	QDialog(parent),
	m_target(target)
{
	setWindowTitle(tr("Mit MIDI-Trigger verbinden"));
	setWindowIcon(embed::getIconPixmap("controller"));
	setModal(true);

	auto layout = new QVBoxLayout(this);
	auto title = new QLabel(QString("<b>%1</b>").arg(MidiTriggerMap::targetName(target).toHtmlEscaped()), this);
	layout->addWidget(title);
	auto info = new QLabel(tr("Jeder Druck auf das Pad (CC-Wert steigt von 0 auf mehr als 0) schaltet um: "
		"stumm \xe2\x86\x94 an. Das Loslassen wird ignoriert."), this);
	info->setWordWrap(true);
	layout->addWidget(info);

	auto form = new QFormLayout;
	m_channel = makeChannelBox(this);
	m_controller = makeControllerBox(this);
	m_device = new QComboBox(this);
	form->addRow(tr("Kanal:"), m_channel);
	form->addRow(tr("CC:"), m_controller);
	form->addRow(tr("Ger\xc3\xa4t:"), m_device);
	layout->addLayout(form);

	m_learnButton = new QPushButton(embed::getIconPixmap("record"), tr("Erkennen (Pad dr\xc3\xbc" "cken)"), this);
	m_learnButton->setCheckable(true);
	layout->addWidget(m_learnButton);
	m_status = new QLabel(this);
	m_status->setWordWrap(true);
	layout->addWidget(m_status);

	auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
	layout->addWidget(buttons);

	const auto existing = MidiTriggerMap::instance()->entryFor(target);
	m_channel->setValue(existing ? existing->channel : 0);
	m_controller->setValue(existing ? existing->controller : 0);
	fillDeviceCombo(m_device, existing ? existing->device : QString());
	if (existing)
	{
		auto remove = buttons->addButton(tr("Trigger entfernen"), QDialogButtonBox::DestructiveRole);
		connect(remove, &QPushButton::clicked, this, [this] {
			MidiTriggerMap::instance()->removeTrigger(m_target);
			reject();
		});
	}

	connect(m_learnButton, &QPushButton::toggled, this, &MidiTriggerDialog::setLearning);
	connect(MidiTriggerMap::instance(), &MidiTriggerMap::ccReceived, this, &MidiTriggerDialog::learned);
	connect(buttons, &QDialogButtonBox::accepted, this, &MidiTriggerDialog::apply);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

	// a new trigger starts with MIDI learn, that is the common case
	if (!existing) { m_learnButton->setChecked(true); }
}




MidiTriggerDialog::~MidiTriggerDialog()
{
	MidiTriggerMap::instance()->setLearning(false);
}




void MidiTriggerDialog::setLearning(bool learning)
{
	MidiTriggerMap::instance()->setLearning(learning);
	m_status->setText(learning ? tr("Warte auf MIDI \xe2\x80\x93 jetzt das Pad dr\xc3\xbc" "cken \xe2\x80\xa6") : QString());
}




void MidiTriggerDialog::learned(int channel, int controller, const QString& device)
{
	if (!m_learnButton->isChecked()) { return; }
	m_channel->setValue(channel);
	m_controller->setValue(controller);
	m_learnButton->setChecked(false);
	m_status->setText(device.isEmpty() ? tr("Erkannt: Kanal %1, CC %2").arg(channel).arg(controller)
		: tr("Erkannt: Kanal %1, CC %2 von %3").arg(channel).arg(controller).arg(device));
}




void MidiTriggerDialog::apply()
{
	if (m_target)
	{
		MidiTriggerMap::instance()->setTrigger(m_target, m_channel->value(), m_controller->value(), deviceOf(m_device));
	}
	accept();
}




void MidiTriggerDialog::execFor(QWidget* parent, BoolModel* target)
{
	if (target == nullptr) { return; }

	// a controller connection would overwrite the toggled state all the time: only one of both
	if (ControllerConnection* connection = target->controllerConnection())
	{
		const QString name = connection->getController() ? connection->getController()->name() : tr("Controller");
		const auto answer = QMessageBox::question(parent, tr("Mit MIDI-Trigger verbinden"),
			tr("Dieser Schalter ist bereits mit \"%1\" verbunden. Controller-Verbindung und MIDI-Trigger "
				"w\xc3\xbcrden sich gegenseitig \xc3\xbc" "berschreiben.\n\n"
				"Controller-Verbindung entfernen und stattdessen einen MIDI-Trigger setzen?").arg(name),
			QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
		if (answer != QMessageBox::Yes) { return; }
	}

	MidiTriggerDialog dialog(parent, target);
	if (dialog.exec() == QDialog::Accepted && target->controllerConnection())
	{
		delete target->controllerConnection();
		target->setControllerConnection(nullptr);
	}
}




// ---------------------------------------------------------------------------------------------------------------

QPointer<MidiTriggerManagerDialog> MidiTriggerManagerDialog::s_instance;

namespace
{
enum Column { ColTarget, ColDevice, ColChannel, ColController, ColLearn, ColDelete, ColCount };
}




void MidiTriggerManagerDialog::showDialog(QWidget* parent)
{
	if (!s_instance)
	{
		s_instance = new MidiTriggerManagerDialog(parent);
		s_instance->setAttribute(Qt::WA_DeleteOnClose);
	}
	s_instance->show();
	s_instance->raise();
	s_instance->activateWindow();
}




MidiTriggerManagerDialog::MidiTriggerManagerDialog(QWidget* parent) :
	QDialog(parent)
{
	setWindowTitle(tr("MIDI-Trigger"));
	setWindowIcon(embed::getIconPixmap("controller"));
	resize(720, 320);

	auto layout = new QVBoxLayout(this);
	auto info = new QLabel(tr("MIDI-Trigger schalten Mute-Schalter per Pad um (Rechtsklick auf einen Mute-Schalter "
		"\xe2\x86\x92 \"Mit MIDI-Trigger verbinden\xe2\x80\xa6\"). Werden im Projekt gespeichert."), this);
	info->setWordWrap(true);
	layout->addWidget(info);

	m_table = new QTableWidget(0, ColCount, this);
	m_table->setHorizontalHeaderLabels({tr("Ziel"), tr("Ger\xc3\xa4t"), tr("Kanal"), tr("CC"), QString(), QString()});
	m_table->horizontalHeader()->setSectionResizeMode(ColTarget, QHeaderView::Stretch);
	m_table->horizontalHeader()->setSectionResizeMode(ColDevice, QHeaderView::ResizeToContents);
	m_table->verticalHeader()->hide();
	m_table->setSelectionMode(QAbstractItemView::NoSelection);
	m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
	layout->addWidget(m_table);

	m_status = new QLabel(this);
	layout->addWidget(m_status);

	auto buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
	layout->addWidget(buttons);

	// queued: a delete button must not be destroyed inside its own clicked() signal
	connect(MidiTriggerMap::instance(), &MidiTriggerMap::entriesChanged, this, &MidiTriggerManagerDialog::rebuild,
		Qt::QueuedConnection);
	connect(MidiTriggerMap::instance(), &MidiTriggerMap::ccReceived, this, &MidiTriggerManagerDialog::learned);
	rebuild();
}




MidiTriggerManagerDialog::~MidiTriggerManagerDialog()
{
	stopLearning();
}




void MidiTriggerManagerDialog::rebuild()
{
	const auto entries = MidiTriggerMap::instance()->entries();

	// same rows -> only update the values (keeps focus while typing into a spin box)
	bool sameRows = m_table->rowCount() == static_cast<int>(entries.size());
	for (int row = 0; sameRows && row < m_table->rowCount(); ++row)
	{
		sameRows = m_table->item(row, ColTarget)->data(Qt::UserRole).toInt() == entries[row].id;
	}

	if (!sameRows)
	{
		m_table->setRowCount(0);
		m_table->setRowCount(static_cast<int>(entries.size()));
		for (int row = 0; row < static_cast<int>(entries.size()); ++row)
		{
			const int id = entries[row].id;
			auto item = new QTableWidgetItem;
			item->setData(Qt::UserRole, id);
			m_table->setItem(row, ColTarget, item);

			auto device = new QComboBox(m_table);
			auto channel = makeChannelBox(m_table);
			auto controller = makeControllerBox(m_table);
			auto learn = new QPushButton(tr("Lernen"), m_table);
			learn->setToolTip(tr("Pad dr\xc3\xbc" "cken, um Kanal und CC zu \xc3\xbc" "bernehmen"));
			auto remove = new QPushButton(embed::getIconPixmap("cancel"), QString(), m_table);
			remove->setToolTip(tr("Trigger l\xc3\xb6schen"));
			m_table->setCellWidget(row, ColDevice, device);
			m_table->setCellWidget(row, ColChannel, channel);
			m_table->setCellWidget(row, ColController, controller);
			m_table->setCellWidget(row, ColLearn, learn);
			m_table->setCellWidget(row, ColDelete, remove);

			const auto commit = [id, device, channel, controller] {
				for (const auto& e : MidiTriggerMap::instance()->entries())
				{
					if (e.id == id && e.target)
					{
						MidiTriggerMap::instance()->setTrigger(e.target, channel->value(), controller->value(),
							deviceOf(device));
					}
				}
			};
			connect(device, QOverload<int>::of(&QComboBox::currentIndexChanged), this, commit);
			connect(channel, QOverload<int>::of(&QSpinBox::valueChanged), this, commit);
			connect(controller, QOverload<int>::of(&QSpinBox::valueChanged), this, commit);
			connect(learn, &QPushButton::clicked, this, [this, id] { learnFor(id); });
			connect(remove, &QPushButton::clicked, this, [id] { MidiTriggerMap::instance()->removeEntry(id); });
		}
	}

	for (int row = 0; row < static_cast<int>(entries.size()); ++row)
	{
		const auto& e = entries[row];
		m_table->item(row, ColTarget)->setText(MidiTriggerMap::targetName(e.target));
		auto device = static_cast<QComboBox*>(m_table->cellWidget(row, ColDevice));
		if (deviceOf(device) != e.device || device->count() == 0) { MidiTriggerDialog::fillDeviceCombo(device, e.device); }
		auto channel = static_cast<QSpinBox*>(m_table->cellWidget(row, ColChannel));
		auto controller = static_cast<QSpinBox*>(m_table->cellWidget(row, ColController));
		const QSignalBlocker b1(channel), b2(controller);
		channel->setValue(e.channel);
		controller->setValue(e.controller);
	}

	if (m_learningId != 0 && std::ranges::none_of(entries, [this](const auto& e) { return e.id == m_learningId; }))
	{
		stopLearning();
	}
	if (m_learningId == 0)
	{
		m_status->setText(entries.empty() ? tr("Noch keine MIDI-Trigger im Projekt.") : QString());
	}
}




void MidiTriggerManagerDialog::learnFor(int id)
{
	m_learningId = id;
	MidiTriggerMap::instance()->setLearning(true);
	m_status->setText(tr("Warte auf MIDI \xe2\x80\x93 jetzt das Pad dr\xc3\xbc" "cken \xe2\x80\xa6"));
}




void MidiTriggerManagerDialog::learned(int channel, int controller, const QString&)
{
	if (m_learningId == 0) { return; }
	const int id = m_learningId;
	stopLearning();
	for (const auto& e : MidiTriggerMap::instance()->entries())
	{
		if (e.id == id && e.target)
		{
			MidiTriggerMap::instance()->setTrigger(e.target, channel, controller, e.device);
			m_status->setText(tr("Erkannt: Kanal %1, CC %2").arg(channel).arg(controller));
		}
	}
}




void MidiTriggerManagerDialog::stopLearning()
{
	if (m_learningId == 0) { return; }
	m_learningId = 0;
	MidiTriggerMap::instance()->setLearning(false);
	m_status->clear();
}


} // namespace lmms::gui
