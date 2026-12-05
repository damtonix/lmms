/*
 * MixerChannelView.h - the mixer channel view
 *
 * Copyright (c) 2022 saker <sakertooth@gmail.com>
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

#include "MixerChannelView.h"
#include "MidiTriggerDialog.h"
#include "MuteRecorder.h"
#include "MixerChannelLink.h"

#include <QCheckBox>
#include <QFont>
#include <QResizeEvent>
#include <algorithm>
#include <QGraphicsProxyWidget>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "AutomatableButton.h"
#include "CaptionMenu.h"
#include "ColorChooser.h"
#include "ConfigManager.h"
#include "EffectRackView.h"
#include "Fader.h"
#include "FontHelper.h"
#include "CpuMeter.h"
#include "GuiApplication.h"
#include "Knob.h"
#include "LcdWidget.h"
#include "lmms_math.h"
#include "Mixer.h"
#include "MixerView.h"
#include "PeakIndicator.h"
#include "SendButtonIndicator.h"
#include "Song.h"
#include "MixerTrackSync.h"
#include "Track.h"
#include "embed.h"

namespace lmms::gui {
MixerChannelView::MixerChannelView(QWidget* parent, MixerView* mixerView, int channelIndex)
	: QWidget(parent)
	, m_mixerView(mixerView)
	, m_channelIndex(channelIndex)
{
	auto retainSizeWhenHidden = [](QWidget* widget) {
		auto sizePolicy = widget->sizePolicy();
		sizePolicy.setRetainSizeWhenHidden(true);
		widget->setSizePolicy(sizePolicy);
	};

	auto receiveArrowContainer = new QWidget{};
	auto receiveArrowLayout = new QVBoxLayout{receiveArrowContainer};
	m_receiveArrow = new QLabel{};
	m_receiveArrow->setPixmap(embed::getIconPixmap("receive_bg_arrow"));
	receiveArrowLayout->setContentsMargins(0, 0, 0, 0);
	receiveArrowLayout->setSpacing(0);
	receiveArrowLayout->addWidget(m_receiveArrow, 0, Qt::AlignHCenter);

	auto sendButtonContainer = new QWidget{};
	auto sendButtonLayout = new QVBoxLayout{sendButtonContainer};
	m_sendButton = new SendButtonIndicator{this, this, mixerView};
	sendButtonLayout->setContentsMargins(0, 0, 0, 0);
	sendButtonLayout->setSpacing(0);
	sendButtonLayout->addWidget(m_sendButton, 0, Qt::AlignHCenter);

	m_receiveArrowOrSendButton = new QStackedWidget{this};
	m_receiveArrowStackedIndex = m_receiveArrowOrSendButton->addWidget(receiveArrowContainer);
	m_sendButtonStackedIndex = m_receiveArrowOrSendButton->addWidget(sendButtonContainer);
	retainSizeWhenHidden(m_receiveArrowOrSendButton);

	m_sendKnob = new Knob{KnobType::Bright26, this, tr("Channel send amount")};
	retainSizeWhenHidden(m_sendKnob);

	m_sendArrow = new QLabel{};
	m_sendArrow->setPixmap(embed::getIconPixmap("send_bg_arrow"));
	retainSizeWhenHidden(m_sendArrow);

	m_channelNumberLcd = new LcdWidget{2, this};
	m_channelNumberLcd->setValue(channelIndex);
	retainSizeWhenHidden(m_channelNumberLcd);

	const auto mixerChannel = Engine::mixer()->mixerChannel(channelIndex);
	const auto mixerName = mixerChannel->m_name;
	setToolTip(mixerName);
	// Custom: coupled channels show it (badge + tooltip)
	connect(MixerChannelLink::instance(), &MixerChannelLink::linksChanged, this, [this] {
		QStringList names;
		for (int i : MixerChannelLink::partners(this->channelIndex())) { names << Engine::mixer()->mixerChannel(i)->m_name; }
		const QString own = this->mixerChannel()->m_name;
		setToolTip(names.isEmpty() ? own : tr("%1\nGekoppelt mit: %2 (Effekte und Fader)").arg(own, names.join(", ")));
		update();
	});

	m_renameLineEdit = new QLineEdit{mixerName, nullptr};
	m_renameLineEdit->setFixedWidth(65);
	m_renameLineEdit->setFont(adjustedToPixelSize(font(), 11));
	m_renameLineEdit->setReadOnly(true);
	m_renameLineEdit->installEventFilter(this);

	auto renameLineEditScene = new QGraphicsScene{};
	m_renameLineEditView = new QGraphicsView{};
	m_renameLineEditView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_renameLineEditView->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_renameLineEditView->setAttribute(Qt::WA_TransparentForMouseEvents, true);
	m_renameLineEditView->setScene(renameLineEditScene);

	auto renameLineEditProxy = renameLineEditScene->addWidget(m_renameLineEdit);
	renameLineEditProxy->setRotation(-90);
	// The name area takes the extra height when the mixer window grows (the fader keeps its size)
	m_renameLineEditView->setFixedWidth(m_renameLineEdit->height() + 5);
	m_renameLineEditView->setMinimumHeight(m_renameLineEdit->width() + 5);
	m_renameLineEditView->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
	m_renameLineEditView->setFrameShape(QFrame::NoFrame);

	m_muteButton = new AutomatableButton(this, tr("Mute"));
	m_muteButton->setObjectName("btn-mute");
	m_muteButton->setToolTip(tr("Mute this channel"));
	m_muteButton->setCheckable(true);
	m_muteButton->setModel(&mixerChannel->m_muteModel);

	m_soloButton = new AutomatableButton(this, tr("Solo"));
	m_soloButton->setObjectName("btn-solo");
	m_soloButton->setToolTip(tr("Solo this channel"));
	m_soloButton->setCheckable(true);
	m_soloButton->setModel(&mixerChannel->m_soloModel);

	auto soloMuteLayout = new QVBoxLayout();
	soloMuteLayout->setContentsMargins(0, 2, 0, 2);
	soloMuteLayout->setSpacing(2);
	soloMuteLayout->addWidget(m_soloButton, 0, Qt::AlignHCenter);
	soloMuteLayout->addWidget(m_muteButton, 0, Qt::AlignHCenter);
	// Custom (PtH-LMMS): CC of the MIDI trigger that toggles this mute button, editable right here
	soloMuteLayout->addWidget(new MidiTriggerCcBox(&mixerChannel->m_muteModel, this), 0, Qt::AlignHCenter);
	// Custom (PtH-LMMS): computer keyboard key (0-9, A-Z) that toggles this mute button
	soloMuteLayout->addWidget(new MidiTriggerKeyBox(&mixerChannel->m_muteModel, this, true), 0, Qt::AlignHCenter);

	m_fader = new Fader{&mixerChannel->m_volumeModel, tr("Fader %1").arg(channelIndex), this};
	m_fader->setFixedHeight(160);

	m_peakIndicator = new PeakIndicator(this);
	connect(m_fader, &Fader::peakChanged, m_peakIndicator, &PeakIndicator::updatePeak);

	// Custom: CPU load of this channel's effect chain
	// (a removed channel view lives on until deleteLater: it must not touch the mixer any more)
	m_cpuMeter = new CpuMeter([this]() -> std::int64_t {
			if (isHidden() || m_channelIndex < 0 || m_channelIndex >= Engine::mixer()->numChannels()) { return 0; }
			return this->mixerChannel()->m_cpuTime.take();
		},
		tr("effects of this mixer channel"), this);
	m_cpuMeter->setFixedHeight(14);

	m_effectRackView = new EffectRackView{&mixerChannel->m_fxChain, mixerView->m_racksWidget};
	m_effectRackView->setFixedWidth(EffectRackView::DEFAULT_WIDTH);

	auto mainLayout = new QVBoxLayout{this};
	mainLayout->setContentsMargins(2, 3, 2, 3);
	mainLayout->setSpacing(2);

	mainLayout->addWidget(m_receiveArrowOrSendButton, 0, Qt::AlignHCenter);
	mainLayout->addWidget(m_sendKnob, 0, Qt::AlignHCenter);
	mainLayout->addWidget(m_sendArrow, 0, Qt::AlignHCenter);
	mainLayout->addWidget(m_channelNumberLcd, 0, Qt::AlignHCenter);
	mainLayout->addSpacing(18); // Custom: room for the track type icon (painted in paintEvent)
	mainLayout->addWidget(m_renameLineEditView, 1, Qt::AlignHCenter);
	mainLayout->addLayout(soloMuteLayout);
	mainLayout->addWidget(m_peakIndicator);
	mainLayout->addWidget(m_cpuMeter);
	mainLayout->addWidget(m_fader, 0, Qt::AlignHCenter);

	connect(m_renameLineEdit, &QLineEdit::editingFinished, this, &MixerChannelView::renameFinished);

	setFocusPolicy(Qt::StrongFocus);
}

void MixerChannelView::contextMenuEvent(QContextMenuEvent*)
{
	auto contextMenu = new CaptionMenu(mixerChannel()->m_name, this);
	// Custom: track channels follow their track (position, existence)
	const bool trackChannel = mixerChannel()->isTrackChannel();

	if (!isMasterChannel() && !trackChannel) // no move-options in master
	{
		contextMenu->addAction(tr("Move &left"), this, &MixerChannelView::moveChannelLeft);
		contextMenu->addAction(tr("Move &right"), this, &MixerChannelView::moveChannelRight);
	}

	contextMenu->addAction(tr("Rename &channel"), this, &MixerChannelView::renameChannel);
	contextMenu->addSeparator();

	if (!isMasterChannel() && !trackChannel) // no remove-option in master
	{
		contextMenu->addAction(
			embed::getIconPixmap("cancel"), tr("R&emove channel"), this, &MixerChannelView::removeChannel);
		contextMenu->addSeparator();
	}

	contextMenu->addAction(
		embed::getIconPixmap("cancel"), tr("Remove &unused channels"), this, &MixerChannelView::removeUnusedChannels);
	contextMenu->addSeparator();

	// Custom (PtH-LMMS): couple ("entangle") channels: shared effects and fader
	if (!isMasterChannel())
	{
		auto linkMenu = contextMenu->addMenu(tr("Koppeln mit (Effekte + Fader)"));
		const int self = channelIndex();
		const auto partners = MixerChannelLink::partners(self);
		Mixer* mx = Engine::mixer();
		for (int i = 1; i < static_cast<int>(mx->numChannels()); ++i)
		{
			if (i == self) { continue; }
			auto action = linkMenu->addAction(QString("%1: %2").arg(i).arg(mx->mixerChannel(i)->m_name));
			action->setCheckable(true);
			action->setChecked(std::ranges::find(partners, i) != partners.end());
			connect(action, &QAction::triggered, this, [this, self, i](bool on) {
				if (!on) { MixerChannelLink::instance()->unlink(self); return; }
				if (!mixerChannel()->m_fxChain.isEmpty()
					&& QMessageBox::question(this, tr("Kan\xc3\xa4le koppeln"),
						tr("Dieser Kanal \xc3\xbc" "bernimmt die Effekte und den Fader von Kanal %1. "
							"Seine eigenen Effekte werden dabei ersetzt.\n\nFortfahren?").arg(i)) != QMessageBox::Yes)
				{
					return;
				}
				MixerChannelLink::instance()->link(self, i);
			});
		}
		if (!partners.empty())
		{
			linkMenu->addSeparator();
			linkMenu->addAction(embed::getIconPixmap("edit_unlink"), tr("Kopplung l\xc3\xb6sen"), this,
				[self] { MixerChannelLink::instance()->unlink(self); });
		}
		contextMenu->addSeparator();
	}

	// Custom (PtH-LMMS): record mute changes live as automation (instrument channels only)
	{
		auto rec = contextMenu->addAction(embed::getIconPixmap("record"),
			tr("Mute live aufnehmen (Automation, Instrument-Kan\xc3\xa4le)"), this, [](bool on) { MuteRecorder::instance()->setArmed(on); });
		rec->setCheckable(true);
		rec->setChecked(MuteRecorder::instance()->isArmed());
		contextMenu->addSeparator();
	}

	auto colorMenu = QMenu{tr("Color"), this};
	colorMenu.setIcon(embed::getIconPixmap("colorize"));
	colorMenu.addAction(tr("Change"), this, &MixerChannelView::selectColor);
	colorMenu.addAction(tr("Reset"), this, &MixerChannelView::resetColor);
	colorMenu.addAction(tr("Pick random"), this, &MixerChannelView::randomizeColor);
	contextMenu->addMenu(&colorMenu);

	contextMenu->exec(QCursor::pos());
	delete contextMenu;
}

void MixerChannelView::paintEvent(QPaintEvent*)
{
	static constexpr auto innerBorderSize = 3;
	static constexpr auto outerBorderSize = 1;

	const auto channel = mixerChannel();
	const auto isActive = m_mixerView->currentMixerChannel() == this;
	const auto width = rect().width();
	const auto height = rect().height();
	auto painter = QPainter{this};

	if (channel->color().has_value() && !channel->m_muteModel.value())
	{
		painter.fillRect(rect(), channel->color()->darker(isActive ? 120 : 150));
	}
	else { painter.fillRect(rect(), isActive ? backgroundActive().color() : painter.background().color()); }

	// inner border
	painter.setPen(isActive ? strokeInnerActive() : strokeInnerInactive());
	painter.drawRect(1, 1, width - innerBorderSize, height - innerBorderSize);

	// outer border
	painter.setPen(isActive ? strokeOuterActive() : strokeOuterInactive());
	painter.drawRect(0, 0, width - outerBorderSize, height - outerBorderSize);

	// Custom: channels belonging to a track show the track type; group members/groups show the group color
	if (const auto track = MixerTrackSync::trackByUid(channel->m_ownerUid))
	{
		const bool isGroup = track->type() == Track::Type::Group;
		const auto group = isGroup ? track : MixerTrackSync::busGroupOf(track);
		if (group != nullptr)
		{
			const QColor groupColor = group->color().value_or(QColor(143, 166, 192));
			if (isGroup) { painter.fillRect(2, 2, width - 4, 5, groupColor); }   // bar on top: the group bus itself
			else
			{	// member: thin, slightly muted stripe on the left, so the group bus stands out
				QColor memberColor = groupColor;
				memberColor.setAlpha(170);
				painter.fillRect(2, 2, 2, height - 4, memberColor);
			}
		}
		if (channel->m_frozen)
		{
			// frozen with its track: icy veil, freeze icon instead of the track type
			painter.fillRect(rect().adjusted(2, 2, -2, -2), QColor(120, 180, 255, 45));
		}
		const char* icon = channel->m_frozen ? "freeze" : isGroup ? "folder"
			: track->type() == Track::Type::Sample ? "sample_track" : "instrument_track";
		// below the channel number, above the name
		const auto lcd = m_channelNumberLcd->geometry();
		// coupled: the icon moves left, the coupling badge sits right of it
		const int shift = channel->m_linkGroup > 0 && !MixerChannelLink::partners(channelIndex()).empty() ? 7 : 0;
		painter.drawPixmap(lcd.center().x() - 7 - shift, lcd.bottom() + 5, embed::getIconPixmap(icon, 14, 14));
	}
	else if (const auto group = MixerTrackSync::groupFedBy(channel))
	{
		// independent channel sending back into a group bus: dashed stripe in the group color
		const QColor groupColor = group->color().value_or(QColor(143, 166, 192));
		QColor returnColor = groupColor;
		returnColor.setAlpha(170);
		for (int y = 2; y < height - 2; y += 8) { painter.fillRect(2, y, 2, std::min(5, height - 2 - y), returnColor); }
	}

	// Custom: coupled channels: stripe on the right and a numbered badge in the color of their group
	if (channel->m_linkGroup > 0 && !MixerChannelLink::partners(channelIndex()).empty())
	{
		const QColor linkColor = MixerChannelLink::groupColor(channel->m_linkGroup);
		painter.fillRect(width - 5, 2, 3, height - 4, linkColor);
		const auto lcd = m_channelNumberLcd->geometry();
		const QRect badge(lcd.center().x() + 1, lcd.bottom() + 5, 14, 14);
		painter.setRenderHint(QPainter::Antialiasing);
		painter.setPen(Qt::NoPen);
		painter.setBrush(linkColor);
		painter.drawEllipse(badge);
		QFont f = font();
		f.setPixelSize(10);
		f.setBold(true);
		painter.setFont(f);
		painter.setPen(QColor(20, 20, 20));
		painter.drawText(badge, Qt::AlignCenter, QString::number(channel->m_linkGroup));
	}
}

void MixerChannelView::mousePressEvent(QMouseEvent*)
{
	if (m_mixerView->currentMixerChannel() != this) { m_mixerView->setCurrentMixerChannel(this); }
}

void MixerChannelView::mouseDoubleClickEvent(QMouseEvent*)
{
	renameChannel();
}

void MixerChannelView::keyPressEvent(QKeyEvent* ke)
{
	if (ke->key() == Qt::Key_Enter || ke->key() == Qt::Key_Return)
	{
		if (m_inRename)
		{
			renameFinished();
		}
	}
	else
	{
		ke->ignore();
	}
}

void MixerChannelView::setChannelIndex(int index)
{
	m_channelNumberLcd->setValue(index);
	m_channelIndex = index;
}

void MixerChannelView::renameChannel()
{
	m_inRename = true;
	setToolTip("");
	m_renameLineEdit->setReadOnly(false);

	m_channelNumberLcd->hide();
	m_renameLineEdit->setFixedWidth(m_renameLineEdit->width());
	m_renameLineEdit->setText(mixerChannel()->m_name);

	m_renameLineEditView->setFocus();
	m_renameLineEdit->selectAll();
	m_renameLineEdit->setFocus();
}

void MixerChannelView::renameFinished()
{
	m_inRename = false;

	m_renameLineEdit->deselect();
	m_renameLineEdit->setReadOnly(true);
	m_renameLineEdit->setFixedWidth(m_renameLineEdit->width());
	m_channelNumberLcd->show();

	auto newName = m_renameLineEdit->text();
	setFocus();

	const auto mc = mixerChannel();
	// Custom: renaming a track channel renames its track (the channel follows)
	if (auto track = MixerTrackSync::trackByUid(mc->m_ownerUid); track != nullptr && !newName.isEmpty())
	{
		if (track->name() != newName) { track->setName(newName); }
		setToolTip(newName);
		return;
	}
	if (!newName.isEmpty() && mc->m_name != newName)
	{
		mc->m_name = newName;
		m_renameLineEdit->setText(elideName(newName));
		Engine::getSong()->setModified();
	}

	setToolTip(mc->m_name);
}

void MixerChannelView::resetColor()
{
	if (auto track = MixerTrackSync::trackByUid(mixerChannel()->m_ownerUid)) { track->setColor(std::nullopt); }
	mixerChannel()->setColor(std::nullopt);
	Engine::getSong()->setModified();
	update();
}

void MixerChannelView::selectColor()
{
	const auto channel = mixerChannel();

	const auto initialColor = channel->color().value_or(backgroundActive().color());
	const auto* colorChooser = ColorChooser{this}.withPalette(ColorChooser::Palette::Mixer);
	const auto newColor = colorChooser->getColor(initialColor);

	if (!newColor.isValid()) { return; }

	channel->setColor(newColor);
	if (auto track = MixerTrackSync::trackByUid(channel->m_ownerUid)) { track->setColor(newColor); }

	Engine::getSong()->setModified();
	update();
}

void MixerChannelView::randomizeColor()
{
	auto channel = mixerChannel();
	channel->setColor(ColorChooser::getPalette(ColorChooser::Palette::Mixer)[fastRand(48)]);
	if (auto track = MixerTrackSync::trackByUid(channel->m_ownerUid)) { track->setColor(channel->color()); }
	Engine::getSong()->setModified();
	update();
}

bool MixerChannelView::confirmRemoval(int index)
{
	// if config variable is set to false, there is no need for user confirmation
	bool needConfirm = ConfigManager::inst()->value("ui", "mixerchanneldeletionwarning", "1").toInt();
	if (!needConfirm) { return true; }

	// is the channel is not in use, there is no need for user confirmation
	if (!getGUI()->mixerView()->getMixer()->isChannelInUse(index)) { return true; }

	QString messageRemoveTrack = tr("This Mixer Channel is being used.\n"
									"Are you sure you want to remove this channel?\n\n"
									"Warning: This operation can not be undone.");

	QString messageTitleRemoveTrack = tr("Confirm removal");
	QString askAgainText = tr("Don't ask again");
	auto askAgainCheckBox = new QCheckBox(askAgainText, nullptr);
	auto onCheckedStateChanged = [](auto state) {
		// Invert button state, if it's checked we *shouldn't* ask again
		ConfigManager::inst()->setValue("ui", "mixerchanneldeletionwarning", state != Qt::Unchecked ? "0" : "1");
	};

#if (QT_VERSION >= QT_VERSION_CHECK(6, 7, 0))
	connect(askAgainCheckBox, &QCheckBox::checkStateChanged, onCheckedStateChanged);
#else
	connect(askAgainCheckBox, &QCheckBox::stateChanged, onCheckedStateChanged);
#endif

	QMessageBox mb;
	mb.setText(messageRemoveTrack);
	mb.setWindowTitle(messageTitleRemoveTrack);
	mb.setIcon(QMessageBox::Warning);
	mb.addButton(QMessageBox::Cancel);
	mb.addButton(QMessageBox::Ok);
	mb.setCheckBox(askAgainCheckBox);
	mb.setDefaultButton(QMessageBox::Cancel);

	int answer = mb.exec();

	return answer == QMessageBox::Ok;
}

void MixerChannelView::removeChannel()
{
	if (!confirmRemoval(m_channelIndex)) { return; }
	auto mix = getGUI()->mixerView();
	mix->deleteChannel(m_channelIndex);
}

void MixerChannelView::removeUnusedChannels()
{
	auto mix = getGUI()->mixerView();
	mix->deleteUnusedChannels();
}

void MixerChannelView::moveChannelLeft()
{
	auto mix = getGUI()->mixerView();
	mix->moveChannelLeft(m_channelIndex);
}

void MixerChannelView::moveChannelRight()
{
	auto mix = getGUI()->mixerView();
	mix->moveChannelRight(m_channelIndex);
}

QString MixerChannelView::elideName(const QString& name)
{
	const auto maxTextHeight = m_renameLineEdit->width();
	const auto metrics = QFontMetrics{m_renameLineEdit->font()};
	const auto elidedName = metrics.elidedText(name, Qt::ElideRight, maxTextHeight);
	return elidedName;
}

void MixerChannelView::resizeEvent(QResizeEvent* event)
{
	QWidget::resizeEvent(event);
	updateNameArea();
}

void MixerChannelView::updateNameArea()
{
	// The line edit is rotated by -90 degrees, so its width is the visible text height
	const int length = std::max(20, m_renameLineEditView->height() - 5);
	if (m_renameLineEdit->width() != length)
	{
		m_renameLineEdit->setFixedWidth(length);
	}
	if (auto scene = m_renameLineEditView->scene())
	{
		scene->setSceneRect(scene->itemsBoundingRect());
		m_renameLineEditView->centerOn(scene->sceneRect().center());
	}
	if (!m_inRename)
	{
		m_renameLineEdit->setText(elideName(mixerChannel()->m_name));
		m_renameLineEdit->setCursorPosition(0);
	}
}

MixerChannel* MixerChannelView::mixerChannel() const
{
	return Engine::mixer()->mixerChannel(m_channelIndex);
}

void MixerChannelView::reset()
{
	m_peakIndicator->resetPeakToMinusInf();
}

} // namespace lmms::gui
