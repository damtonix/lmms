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

#include <cmath>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QWheelEvent>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QGraphicsProxyWidget>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QKeySequenceEdit>
#include <QPlainTextEdit>
#include <QTextEdit>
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
#include "GuiApplication.h"
#include "Fader.h"
#include "MixerChannelView.h"
#include "MixerView.h"
#include "SampleTrack.h"
#include "Mixer.h"
#include "Track.h"
#include "TextFloat.h"
#include "Song.h"
#include "PatternStore.h"
#include "MidiClip.h"
#include "InstrumentTrack.h"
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
	box->setRange(-1, MidiControllerCount - 1);
	box->setSpecialValueText(MidiTriggerDialog::tr("\xe2\x80\x93"));
	box->setToolTip(MidiTriggerDialog::tr("CC-Nummer (\xe2\x80\x93 = kein CC, nur Taste)"));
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
	auto info = new QLabel(tr("Jeder Pad-Druck schaltet um \xe2\x80\x93 egal ob das Pad auf Toggle oder Momentary steht "
		"(das Loslassen eines Momentary-Pads z\xc3\xa4hlt nicht). Zus\xc3\xa4tzlich oder stattdessen geht eine Taste der "
		"Computertastatur (0\xe2\x80\x93" "9, A\xe2\x80\x93Z), die bei jedem Druck umschaltet."), this);
	info->setWordWrap(true);
	layout->addWidget(info);

	auto form = new QFormLayout;
	m_channel = makeChannelBox(this);
	m_controller = makeControllerBox(this);
	m_device = new QComboBox(this);
	form->addRow(tr("Kanal:"), m_channel);
	form->addRow(tr("CC:"), m_controller);
	form->addRow(tr("Ger\xc3\xa4t:"), m_device);
	m_key = new MidiTriggerKeyBox(nullptr, this, false);
	form->addRow(tr("Taste:"), m_key);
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
	m_key->setKey(existing ? existing->key : 0);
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
		auto* map = MidiTriggerMap::instance();
		if (m_controller->value() < 0 && m_key->key() == 0)
		{
			map->removeTrigger(m_target);
		}
		else
		{
			map->setTrigger(m_target, m_channel->value(), m_controller->value(), deviceOf(m_device));
			map->setKey(m_target, m_key->key());
		}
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
enum Column { ColTarget, ColDevice, ColChannel, ColController, ColKey, ColLearn, ColDelete, ColCount };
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
	setWindowTitle(tr("MIDI-/Tasten-Trigger"));
	setWindowIcon(embed::getIconPixmap("controller"));
	resize(880, 340);

	auto layout = new QVBoxLayout(this);
	auto info = new QLabel(tr("MIDI-Trigger schalten Mute-Schalter per Pad um (Rechtsklick auf einen Mute-Schalter "
		"\xe2\x86\x92 \"Mit MIDI-Trigger verbinden\xe2\x80\xa6\"). Werden im Projekt gespeichert."), this);
	info->setWordWrap(true);
	layout->addWidget(info);

	m_table = new QTableWidget(0, ColCount, this);
	m_table->setHorizontalHeaderLabels({tr("Ziel"), tr("Ger\xc3\xa4t"), tr("Kanal"), tr("CC"), tr("Taste"), QString(), QString()});
	m_table->horizontalHeader()->setSectionResizeMode(ColTarget, QHeaderView::Stretch);
	m_table->horizontalHeader()->setMinimumSectionSize(30);
	m_table->setColumnWidth(ColDevice, 170);
	m_table->setColumnWidth(ColChannel, 70);
	m_table->setColumnWidth(ColController, 64);
	m_table->setColumnWidth(ColKey, 54);
	m_table->setColumnWidth(ColLearn, 70);
	m_table->setColumnWidth(ColDelete, 34);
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
			m_table->setCellWidget(row, ColKey, new MidiTriggerKeyBox(entries[row].target, m_table, false));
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





// ---------------------------------------------------------------------------------------------------------------

MidiTriggerCcBox::MidiTriggerCcBox(BoolModel* target, QWidget* parent) :
	QSpinBox(parent),
	m_target(target)
{
	setRange(-1, MidiControllerCount - 1);
	setSpecialValueText(tr("CC"));
	setButtonSymbols(QAbstractSpinBox::NoButtons);
	setAlignment(Qt::AlignCenter);
	setKeyboardTracking(false); // typing "20" must not create a trigger for CC 2 first
	setFocusPolicy(Qt::ClickFocus);
	setFixedWidth(34);
	QFont f = font();
	f.setPixelSize(10);
	setFont(f);
	setToolTip(tr("MIDI-Trigger f\xc3\xbcr Mute: CC-Nummer des Pads.\n"
		"Zahl eingeben (Enter) oder nach Klick mit dem Mausrad \xc3\xa4ndern.\n"
		"Rechtsklick: Pad lernen, Kanal/Ger\xc3\xa4t einstellen."));

	connect(this, QOverload<int>::of(&QSpinBox::valueChanged), this, &MidiTriggerCcBox::commit);
	connect(lineEdit(), &QLineEdit::editingFinished, this, [this] {
		// an emptied field means "no trigger"
		if (lineEdit()->text().trimmed().isEmpty()) { setValue(-1); }
	});
	connect(MidiTriggerMap::instance(), &MidiTriggerMap::entriesChanged, this, &MidiTriggerCcBox::refresh);
	refresh();
}




void MidiTriggerCcBox::refresh()
{
	const auto entry = MidiTriggerMap::instance()->entryFor(m_target);
	const bool active = entry && entry->controller >= 0; // an entry may have only a key
	const QSignalBlocker blocker(this);
	setValue(active ? entry->controller : -1);
	// the theme's style sheet wins over the palette: color via a local style sheet
	setStyleSheet(active ? "QSpinBox { color: #ffc850; font-weight: bold; }" : "QSpinBox { color: #8c8c8c; }");
}




void MidiTriggerCcBox::commit(int value)
{
	if (!m_target) { return; }
	auto* map = MidiTriggerMap::instance();
	if (value < 0)
	{
		map->clearController(m_target); // a key stays
		return;
	}
	const auto entry = map->entryFor(m_target);
	if (!entry && m_target->controllerConnection())
	{
		// same rule as the dialog: no trigger on top of a controller connection without asking
		MidiTriggerDialog::execFor(window(), m_target);
		refresh();
		return;
	}
	map->setTrigger(m_target, entry ? entry->channel : 0, value, entry ? entry->device : QString());
}




void MidiTriggerCcBox::wheelEvent(QWheelEvent* event)
{
	// scrolling over the mixer must not change triggers by accident
	if (hasFocus()) { QSpinBox::wheelEvent(event); }
	else { event->ignore(); }
}




void MidiTriggerCcBox::contextMenuEvent(QContextMenuEvent* event)
{
	QMenu menu(this);
	menu.addAction(embed::getIconPixmap("controller"), tr("MIDI-Trigger einstellen / Pad lernen\xe2\x80\xa6"), this,
		[this] { if (m_target) { MidiTriggerDialog::execFor(window(), m_target); } });
	if (const auto e = MidiTriggerMap::instance()->entryFor(m_target); e && e->controller >= 0)
	{
		menu.addAction(embed::getIconPixmap("cancel"), tr("CC entfernen"), this,
			[this] { MidiTriggerMap::instance()->clearController(m_target); });
	}
	menu.exec(event->globalPos());
}




// ---------------------------------------------------------------------------------------------------------------

namespace
{

//! Is the user typing somewhere? Then keys belong to that widget, never to a trigger.
bool isTextInput(const QWidget* w)
{
	if (w == nullptr) { return false; }
	if (qobject_cast<const QLineEdit*>(w) || qobject_cast<const QTextEdit*>(w)
		|| qobject_cast<const QPlainTextEdit*>(w) || qobject_cast<const QAbstractSpinBox*>(w)
		|| qobject_cast<const QKeySequenceEdit*>(w))
	{
		return true;
	}
	if (auto combo = qobject_cast<const QComboBox*>(w); combo && combo->isEditable()) { return true; }
	// a text field inside a graphics view (e.g. the rotated rename field of a mixer channel)
	if (auto view = qobject_cast<const QGraphicsView*>(w); view && view->scene())
	{
		if (auto proxy = dynamic_cast<QGraphicsProxyWidget*>(view->scene()->focusItem()); proxy && proxy->widget())
		{
			QWidget* inner = proxy->widget()->focusWidget() ? proxy->widget()->focusWidget() : proxy->widget();
			if (auto edit = qobject_cast<QLineEdit*>(inner)) { return !edit->isReadOnly(); }
			if (isTextInput(inner)) { return true; }
		}
	}
	// e.g. the line edit inside a spin box or an editable combo box
	return w->parentWidget() && (qobject_cast<const QAbstractSpinBox*>(w->parentWidget())
		|| qobject_cast<const QComboBox*>(w->parentWidget()));
}

//! Plain 0-9 / A-Z (keypad digits too, no Ctrl/Alt/Meta/Shift) -> Qt key, else 0
int plainTriggerKey(const QKeyEvent* event)
{
	const auto mods = event->modifiers() & ~Qt::KeypadModifier;
	if (mods != Qt::NoModifier) { return 0; }
	return MidiTriggerMap::isSupportedKey(event->key()) ? event->key() : 0;
}

bool keyIsAssigned(int key)
{
	const auto entries = MidiTriggerMap::instance()->entries();
	return std::ranges::any_of(entries, [key](const auto& e) { return e.key == key; });
}

//! Ctrl + trigger selects tracks, Ctrl + Left/Right then rotates the variants (A, B, C ...) of their clips
//! at the play position. The selection lives as long as Ctrl is held.
class VariantSwitcher
{
public:
	static bool hasSelection()
	{
		std::erase_if(s_tracks, [](const QPointer<Track>& t) { return t.isNull(); });
		return !s_tracks.empty();
	}

	static void clear() { s_tracks.clear(); }

	//! Adds the track(s) behind a trigger target to the selection
	static void select(BoolModel* target, bool quiet = false)
	{
		const auto where = MidiTriggerMap::locate(target);
		if (!where) { return; }
		const auto [kind, index] = *where;
		std::vector<Track*> tracks;
		switch (kind)
		{
			case MidiTriggerMap::TargetKind::SongTrackMute:
				addWithChildren(Engine::getSong()->tracks()[index], tracks);
				break;
			case MidiTriggerMap::TargetKind::PatternTrackMute:
				tracks.push_back(Engine::patternStore()->tracks()[index]);
				break;
			case MidiTriggerMap::TargetKind::MixerChannelMute:
				// the instrument tracks that play into this mixer channel
				for (Track* t : Engine::getSong()->tracks())
				{
					if (auto it = dynamic_cast<InstrumentTrack*>(t); it && it->mixerChannelModel()->value() == index)
					{
						tracks.push_back(t);
					}
				}
				break;
		}
		for (Track* t : tracks)
		{
			if (std::ranges::none_of(s_tracks, [t](const QPointer<Track>& p) { return p == t; })) { s_tracks.emplace_back(t); }
		}

		if (quiet) { return; }
		QStringList names;
		for (const auto& t : s_tracks) { if (t) { names << t->name(); } }
		showMessage(QObject::tr("Varianten umschalten"),
			names.isEmpty() ? QObject::tr("Keine Instrument-Spur zu diesem Trigger.")
				: QObject::tr("%1\nAlt halten, \xe2\x86\x90 / \xe2\x86\x92 wechselt A, B, C \xe2\x80\xa6").arg(names.join(", ")),
			embed::getIconPixmap("pattern_track"), 2500);
	}

	static void rotate(int direction)
	{
		QStringList result;
		bool any = false;
		for (const auto& track : s_tracks)
		{
			if (!track) { continue; }
			for (MidiClip* clip : clipsAtPlayPosition(track))
			{
				if (clip->variantCount() <= 1) { continue; }
				clip->setActiveVariant(clip->activeVariant() + direction);
				result << QString("%1: %2 (%3)").arg(track->name(), MidiClip::variantName(clip->activeVariant()))
					.arg(clip->variantCount());
				any = true;
			}
		}
		showMessage(QObject::tr("Variante"),
			any ? result.join("\n") : QObject::tr("An der Abspielposition liegt bei den gew\xc3\xa4hlten Spuren kein Block "
				"mit Varianten (Rechtsklick auf einen Block \xe2\x86\x92 Varianten)."),
			embed::getIconPixmap("pattern_track"), any ? 1500 : 3000);
	}

private:
	//! one message at a time (switching fast must not stack them)
	static void showMessage(const QString& title, const QString& text, const QPixmap& icon, int timeout)
	{
		static QPointer<TextFloat> s_float;
		if (s_float) { s_float->deleteLater(); }
		s_float = TextFloat::displayMessage(title, text, icon, timeout);
	}

	static void addWithChildren(Track* track, std::vector<Track*>& out)
	{
		out.push_back(track);
		for (Track* child : track->childTracks()) { addWithChildren(child, out); }
	}

	static std::vector<MidiClip*> clipsAtPlayPosition(Track* track)
	{
		std::vector<MidiClip*> clips;
		if (track->trackContainer() == Engine::patternStore())
		{
			if (auto clip = dynamic_cast<MidiClip*>(track->getClip(Engine::patternStore()->currentPattern())))
			{
				clips.push_back(clip);
			}
			return clips;
		}
		const TimePos pos = Engine::getSong()->getPlayPos(Song::PlayMode::Song);
		for (Clip* c : track->getClips())
		{
			auto clip = dynamic_cast<MidiClip*>(c);
			if (clip && clip->startPosition() <= pos && pos < clip->endPosition()) { clips.push_back(clip); }
		}
		return clips;
	}

	static inline std::vector<QPointer<Track>> s_tracks;
};



//! Alt + trigger focuses the trigger's mixer channel in the mixer (for an instrument/sample track: its own
//! channel); Alt + Up/Down then sets its fader (never above 0 dB). The selection lives as long as Alt is held.
class VolumeSelector
{
public:
	static bool altHeld()
	{
		return QGuiApplication::queryKeyboardModifiers() & Qt::AltModifier;
	}

	static void clear() { s_channel = -1; }
	static bool hasSelection() { return s_channel > 0 && s_channel < static_cast<int>(Engine::mixer()->numChannels()); }

	static void select(BoolModel* target)
	{
		const int index = channelFor(target);
		MixerView* mixer = getGUI()->mixerView();
		if (index < 0 || mixer == nullptr)
		{
			show(QObject::tr("Mixer"), QObject::tr("Zu diesem Trigger geh\xc3\xb6rt kein Mixer-Kanal."));
			return;
		}
		s_channel = index;
		// bring up the mixer and focus the channel: the mixer's own keys (Up/Down = fader) work on it
		if (mixer->parentWidget() != nullptr) { mixer->parentWidget()->show(); mixer->parentWidget()->raise(); }
		mixer->show();
		mixer->setCurrentMixerChannel(index);
		mixer->setFocus();
		show(QObject::tr("Mixer"), QObject::tr("%1 fokussiert\nAlt halten: \xe2\x86\x91 / \xe2\x86\x93 = Lautst\xc3\xa4rke (max. 0 dB), "
			"\xe2\x86\x90 / \xe2\x86\x92 = Variante A, B, C \xe2\x80\xa6").arg(Engine::mixer()->mixerChannel(index)->m_name));
	}

	//! Alt + Up/Down: the focused channel's fader, one step like the mixer's own keys, capped at 0 dB
	static void adjust(bool up)
	{
		if (!hasSelection()) { return; }
		MixerView* mixer = getGUI()->mixerView();
		if (mixer == nullptr) { return; }
		if (mixer->currentMixerChannel() == nullptr || mixer->currentMixerChannel()->channelIndex() != s_channel)
		{
			mixer->setCurrentMixerChannel(s_channel);
		}
		MixerChannelView* view = mixer->currentMixerChannel();
		if (view == nullptr) { return; }
		FloatModel& volume = Engine::mixer()->mixerChannel(s_channel)->m_volumeModel;
		if (up && volume.value() >= 1.f) { volume.setValue(1.f); return; } // already at 0 dB: no overdriving
		view->fader()->adjust(Qt::NoModifier, up ? Fader::AdjustmentDirection::Up : Fader::AdjustmentDirection::Down);
		if (volume.value() > 1.f) { volume.setValue(1.f); }
	}

private:
	//! The mixer channel that belongs to a mute target: the channel itself, or the track's own channel
	static int channelFor(BoolModel* target)
	{
		const auto where = MidiTriggerMap::locate(target);
		if (!where) { return -1; }
		const auto [kind, index] = *where;
		if (kind == MidiTriggerMap::TargetKind::MixerChannelMute) { return index; }
		Track* track = kind == MidiTriggerMap::TargetKind::SongTrackMute ? Engine::getSong()->tracks()[index]
			: Engine::patternStore()->tracks()[index];
		Mixer* mixer = Engine::mixer();
		for (int i = 1; i < static_cast<int>(mixer->numChannels()); ++i)
		{
			if (mixer->mixerChannel(i)->m_ownerUid == track->uid()) { return i; }
		}
		if (auto it = dynamic_cast<InstrumentTrack*>(track)) { return it->mixerChannelModel()->value(); }
		return -1;
	}

	static void show(const QString& title, const QString& text)
	{
		static QPointer<TextFloat> s_float;
		if (s_float) { s_float->deleteLater(); }
		s_float = TextFloat::displayMessage(title, text, embed::getIconPixmap("mixer"), 2500);
	}

	static inline int s_channel = -1;
};



class TriggerKeyFilter : public QObject
{
public:
	using QObject::QObject;

	bool eventFilter(QObject* watched, QEvent* event) override
	{
		const auto type = event->type();
		if (type == QEvent::KeyRelease)
		{
			// letting go of Alt ends the selection (variants and volume)
			if (static_cast<QKeyEvent*>(event)->key() == Qt::Key_Alt) { VariantSwitcher::clear(); VolumeSelector::clear(); }
			return false;
		}
		if (type == QEvent::ApplicationDeactivate) { VariantSwitcher::clear(); VolumeSelector::clear(); return false; }
		if (type != QEvent::KeyPress && type != QEvent::ShortcutOverride) { return false; }
		if (!watched->isWidgetType()) { return false; }

		auto keyEvent = static_cast<QKeyEvent*>(event);
		const auto mods = keyEvent->modifiers() & ~Qt::KeypadModifier;

		// never while typing, in a menu or in a modal dialog
		if (isTextInput(QApplication::focusWidget()) || isTextInput(static_cast<QWidget*>(watched))) { return false; }
		if (QApplication::activePopupWidget() || QApplication::activeModalWidget()) { return false; }

		// Alt + Up/Down: fader of the focused channel (capped at 0 dB)
		if (mods == Qt::AltModifier && (keyEvent->key() == Qt::Key_Up || keyEvent->key() == Qt::Key_Down)
			&& VolumeSelector::hasSelection())
		{
			if (type == QEvent::ShortcutOverride) { event->accept(); return true; }
			VolumeSelector::adjust(keyEvent->key() == Qt::Key_Up);
			return true;
		}

		// Alt + Left/Right: rotate the variants of the selected tracks
		if (mods == Qt::AltModifier && (keyEvent->key() == Qt::Key_Left || keyEvent->key() == Qt::Key_Right)
			&& VariantSwitcher::hasSelection())
		{
			if (type == QEvent::ShortcutOverride) { event->accept(); return true; }
			VariantSwitcher::rotate(keyEvent->key() == Qt::Key_Left ? -1 : 1);
			return true;
		}

		// Alt + assigned key: focus its mixer channel (Alt+Up/Down = fader) and select its tracks (Alt+Left/Right = clip
		// variants (wins over menu mnemonics like Alt+F, only for assigned keys)
		if (!MidiTriggerMap::instance()->keyTriggersEnabled()) { return false; } // switched off (Ctrl+Alt+K)

		if (mods == Qt::AltModifier && MidiTriggerMap::isSupportedKey(keyEvent->key()) && keyIsAssigned(keyEvent->key()))
		{
			if (type == QEvent::ShortcutOverride) { event->accept(); return true; }
			if (!keyEvent->isAutoRepeat())
			{
				for (const auto& e : MidiTriggerMap::instance()->entries())
				{
					if (e.key == keyEvent->key() && e.target)
					{
						VariantSwitcher::select(e.target, true);
						VolumeSelector::select(e.target);
					}
				}
			}
			return true;
		}

		const int key = plainTriggerKey(keyEvent);
		if (key == 0 || !keyIsAssigned(key)) { return false; }

		if (type == QEvent::ShortcutOverride)
		{
			// an assigned key wins over a single-key shortcut: ask for the plain key press instead
			event->accept();
			return true;
		}
		if (!keyEvent->isAutoRepeat()) { MidiTriggerMap::instance()->triggerKey(key); }
		return true; // also eats auto repeats (and keeps the key from playing a note on the keyboard piano)
	}
};

} // namespace




void MidiTriggerDialog::installKeyHandler()
{
	static TriggerKeyFilter* s_filter = nullptr;
	if (s_filter) { return; }
	s_filter = new TriggerKeyFilter(qApp);
	qApp->installEventFilter(s_filter);
	// a MIDI trigger fired while Ctrl is held selects its tracks for switching clip variants (no toggle)
	MidiTriggerMap::instance()->setSelectHandler([](BoolModel* target) {
		// Alt held: select (focus in the mixer: Alt+Up/Down = fader, Alt+Left/Right = clip variants), no mute toggle
		if (VolumeSelector::altHeld())
		{
			VariantSwitcher::select(target, true);
			VolumeSelector::select(target);
			return true;
		}
		return false;
	});
}




// ---------------------------------------------------------------------------------------------------------------

MidiTriggerKeyBox::MidiTriggerKeyBox(BoolModel* target, QWidget* parent, bool compact) :
	QLineEdit(parent),
	m_target(target),
	m_compact(compact)
{
	setReadOnly(true); // keys are caught in keyPressEvent
	setAlignment(Qt::AlignCenter);
	setFocusPolicy(Qt::ClickFocus);
	setContextMenuPolicy(Qt::DefaultContextMenu);
	if (compact)
	{
		setFixedWidth(34);
		QFont f = font();
		f.setPixelSize(10);
		setFont(f);
	}
	setToolTip(tr("Tasten-Trigger f\xc3\xbcr Mute: anklicken, dann 0\xe2\x80\x93" "9 oder A\xe2\x80\x93Z dr\xc3\xbc" "cken.\n"
		"Entf/R\xc3\xbc" "cktaste = Taste entfernen, Esc = abbrechen.\n"
		"Die Taste schaltet nur, wenn gerade kein Textfeld aktiv ist."));
	connect(MidiTriggerMap::instance(), &MidiTriggerMap::keyTriggersEnabledChanged, this, &MidiTriggerKeyBox::refresh);
	if (m_target)
	{
		connect(MidiTriggerMap::instance(), &MidiTriggerMap::entriesChanged, this, &MidiTriggerKeyBox::refresh);
		const auto entry = MidiTriggerMap::instance()->entryFor(m_target);
		m_key = entry ? entry->key : 0;
	}
	refresh();
}




void MidiTriggerKeyBox::setKey(int key)
{
	m_key = MidiTriggerMap::isSupportedKey(key) ? key : 0;
	refresh();
}




void MidiTriggerKeyBox::refresh()
{
	if (m_target)
	{
		const auto entry = MidiTriggerMap::instance()->entryFor(m_target);
		m_key = entry ? entry->key : 0;
	}
	if (hasFocus())
	{
		setText(m_compact ? QStringLiteral("?") : tr("Taste dr\xc3\xbc" "cken \xe2\x80\xa6"));
		setStyleSheet("QLineEdit { color: #50c8ff; font-weight: bold; }");
		return;
	}
	const bool set = m_key != 0;
	const bool enabled = MidiTriggerMap::instance()->keyTriggersEnabled();
	setText(set ? MidiTriggerMap::keyName(m_key) : (m_compact ? tr("KEY") : tr("\xe2\x80\x93")));
	// keyboard triggers switched off: the key stays, but shown dimmed and struck through
	setStyleSheet(!set ? "QLineEdit { color: #8c8c8c; }"
		: enabled ? "QLineEdit { color: #ffc850; font-weight: bold; }"
		: "QLineEdit { color: #7a6a40; font-weight: bold; text-decoration: line-through; }");
}




void MidiTriggerKeyBox::assign(int key)
{
	m_key = key;
	if (m_target) { MidiTriggerMap::instance()->setKey(m_target, key); }
	clearFocus(); // so the key works right away
	refresh();
}




bool MidiTriggerKeyBox::event(QEvent* event)
{
	// while this field has focus, letters/digits are meant for it, not for single-key shortcuts
	if (event->type() == QEvent::ShortcutOverride)
	{
		const auto keyEvent = static_cast<QKeyEvent*>(event);
		const int k = keyEvent->key();
		if (plainTriggerKey(keyEvent) != 0 || k == Qt::Key_Backspace || k == Qt::Key_Delete || k == Qt::Key_Escape)
		{
			event->accept();
			return true;
		}
	}
	return QLineEdit::event(event);
}




void MidiTriggerKeyBox::keyPressEvent(QKeyEvent* event)
{
	switch (event->key())
	{
		case Qt::Key_Escape:
			clearFocus();
			refresh();
			return;
		case Qt::Key_Backspace:
		case Qt::Key_Delete:
			assign(0);
			return;
		case Qt::Key_Tab:
		case Qt::Key_Backtab:
			QLineEdit::keyPressEvent(event);
			return;
		default:
			break;
	}
	if (const int key = plainTriggerKey(event); key != 0) { assign(key); }
	event->accept(); // everything else is swallowed: this field only takes keys
}




void MidiTriggerKeyBox::focusInEvent(QFocusEvent* event)
{
	QLineEdit::focusInEvent(event);
	refresh();
}




void MidiTriggerKeyBox::focusOutEvent(QFocusEvent* event)
{
	QLineEdit::focusOutEvent(event);
	refresh();
}




void MidiTriggerKeyBox::contextMenuEvent(QContextMenuEvent* event)
{
	QMenu menu(this);
	if (m_target)
	{
		menu.addAction(embed::getIconPixmap("controller"), tr("MIDI-/Tasten-Trigger einstellen\xe2\x80\xa6"), this,
			[this] { if (m_target) { MidiTriggerDialog::execFor(window(), m_target); } });
	}
	auto clear = menu.addAction(embed::getIconPixmap("cancel"), tr("Taste entfernen"), this, [this] { assign(0); });
	clear->setEnabled(m_key != 0);
	menu.exec(event->globalPos());
}

} // namespace lmms::gui
