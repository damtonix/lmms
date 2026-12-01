/*
 * MixerView.cpp - effect-mixer-view for LMMS
 *
 * Copyright (c) 2008-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "MixerView.h"

#include <QTimer>
#include "TrackView.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QVBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QStyle>
#include <QKeyEvent>
#include <QStackedLayout>
#include <QStackedWidget>
#include <QSplitter>

#include "ConfigManager.h"
#include "MixerTrackSync.h"

#include "EffectRackView.h"
#include "Engine.h"
#include "Fader.h"
#include "GuiApplication.h"
#include "Knob.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "Mixer.h"
#include "MixerChannelView.h"
#include "PatternStore.h"
#include "SampleTrack.h"
#include "SendButtonIndicator.h"
#include "Song.h"
#include "SubWindow.h"
#include "TrackContainer.h" // For TrackContainer::TrackList typedef
#include "embed.h"

namespace lmms::gui
{


MixerView::MixerView(Mixer* mixer) :
	QWidget(),
	ModelView(nullptr, this),
	SerializingObjectHook(),
	m_mixer(mixer)
{
	mixer->setHook(this);

	//QPalette pal = palette();
	//pal.setColor(QPalette::Window, QColor(72, 76, 88));
	//setPalette(pal);

	setAutoFillBackground(true);

	setWindowTitle(tr("Mixer"));
	setWindowIcon(embed::getIconPixmap("mixer"));

	// main-layout
	auto ml = new QHBoxLayout{this};

	// Set margins
	ml->setContentsMargins(0, 4, 0, 0);

	// Channel area
	m_channelAreaWidget = new QWidget;
	chLayout = new QHBoxLayout(m_channelAreaWidget);
	chLayout->setSizeConstraint(QLayout::SetMinimumSize);
	chLayout->setSpacing(0);
	chLayout->setContentsMargins(0, 0, 0, 0);
	chLayout->setAlignment(Qt::AlignLeft);
	m_channelAreaWidget->setLayout(chLayout);

	// Custom: area for the channels belonging to tracks
	m_trackChannelAreaWidget = new QWidget;
	m_trackChLayout = new QHBoxLayout(m_trackChannelAreaWidget);
	m_trackChLayout->setSizeConstraint(QLayout::SetMinimumSize);
	m_trackChLayout->setSpacing(0);
	m_trackChLayout->setContentsMargins(0, 0, 0, 0);
	m_trackChLayout->setAlignment(Qt::AlignLeft);

	// create rack layout before creating the first channel
	m_racksWidget = new QWidget;
	m_racksLayout = new QStackedLayout(m_racksWidget);
	m_racksLayout->setContentsMargins(0, 0, 0, 0);
	m_racksWidget->setLayout(m_racksLayout);

	// add master channel
	m_mixerChannelViews.resize(mixer->numChannels());
	MixerChannelView * masterView = new MixerChannelView(this, this, 0);
	connectToSoloAndMute(0);
	m_mixerChannelViews[0] = masterView;

	m_racksLayout->addWidget(m_mixerChannelViews[0]->m_effectRackView);

	ml->addWidget(masterView, 0);

	auto mixerChannelSize = masterView->sizeHint();

	// add mixer channels
	for (int i = 1; i < m_mixerChannelViews.size(); ++i)
	{
		m_mixerChannelViews[i] = new MixerChannelView(areaWidgetFor(i), this, i);
		connectToSoloAndMute(i);
		layoutFor(i)->addWidget(m_mixerChannelViews[i]);
	}

	// add the scrolling section to the main layout
	// class solely for scroll area to pass key presses down
	class ChannelArea : public QScrollArea
	{
		public:
			ChannelArea(QWidget* parent, MixerView* mv) :
				QScrollArea(parent), m_mv(mv) {}
			~ChannelArea() override = default;
			void keyPressEvent(QKeyEvent* e) override
			{
				m_mv->keyPressEvent(e);
			}
		private:
			MixerView* m_mv;
	};
	int const scrollBarExtent = style()->pixelMetric(QStyle::PM_ScrollBarExtent);
	const auto makeArea = [&](QWidget* content) {
		auto area = new ChannelArea(this, this);
		area->setWidget(content);
		area->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		area->setFrameStyle(QFrame::NoFrame);
		area->setMinimumWidth(mixerChannelSize.width());
		area->setWidgetResizable(true);
		area->setMinimumHeight(mixerChannelSize.height() + scrollBarExtent);
		return area;
	};
	m_trackChannelArea = makeArea(m_trackChannelAreaWidget);
	channelArea = makeArea(m_channelAreaWidget);

	// Custom: movable divider between the track channels and the independent channels
	m_splitter = new QSplitter(Qt::Horizontal, this);
	m_splitter->setChildrenCollapsible(false);
	m_splitter->setHandleWidth(7);
	m_splitter->setStyleSheet("QSplitter::handle { background: #5c636c; margin: 0 2px; }");
	m_splitter->addWidget(m_trackChannelArea);
	m_splitter->addWidget(channelArea);
	m_splitter->setStretchFactor(0, 3);
	m_splitter->setStretchFactor(1, 1);
	const auto sizes = ConfigManager::inst()->value("ui", "mixersplitter").split(",");
	if (sizes.size() == 2 && sizes[0].toInt() > 0 && sizes[1].toInt() > 0)
	{
		m_splitter->setSizes({sizes[0].toInt(), sizes[1].toInt()});
	}
	else
	{
		m_splitter->setSizes({mixerChannelSize.width() * 6, mixerChannelSize.width() * 3});
	}
	connect(m_splitter, &QSplitter::splitterMoved, this, [this] {
		const auto s = m_splitter->sizes();
		if (s.size() == 2) { ConfigManager::inst()->setValue("ui", "mixersplitter", QString("%1,%2").arg(s[0]).arg(s[1])); }
	});

	// Custom: old project whose tracks do not own their channels yet -> hint with a migrate button
	auto middle = new QWidget(this);
	auto middleLayout = new QVBoxLayout(middle);
	middleLayout->setContentsMargins(0, 0, 0, 0);
	middleLayout->setSpacing(2);
	auto legacyBanner = new QWidget(middle);
	auto bannerLayout = new QHBoxLayout(legacyBanner);
	bannerLayout->setContentsMargins(6, 2, 6, 2);
	auto bannerText = new QLabel(tr("Altes Projekt: Die Spuren haben noch keine eigenen Mixer-Kan\xc3\xa4le "
		"(Mixer arbeitet wie im normalen LMMS)."), legacyBanner);
	bannerLayout->addWidget(bannerText, 1);
	auto migrateBtn = new QPushButton(tr("Jetzt migrieren..."), legacyBanner);
	migrateBtn->setFocusPolicy(Qt::NoFocus);
	connect(migrateBtn, &QPushButton::clicked, this, [] { getGUI()->mainWindow()->migrateMixer(false); });
	bannerLayout->addWidget(migrateBtn);
	legacyBanner->setObjectName("legacyMixerBanner");
	legacyBanner->setAttribute(Qt::WA_StyledBackground);
	legacyBanner->setStyleSheet("#legacyMixerBanner { background: rgba(240, 200, 80, 40); }");
	// (no track channels in an old project: the left area would only be empty)
	const auto showLegacy = [this, legacyBanner] {
		const bool legacy = Engine::getSong()->legacyMixer();
		legacyBanner->setVisible(legacy);
		m_trackChannelArea->setVisible(!legacy);
	};
	showLegacy();
	connect(Engine::getSong(), &Song::legacyMixerChanged, legacyBanner, showLegacy);
	middleLayout->addWidget(legacyBanner);
	middleLayout->addWidget(m_splitter, 1);
	ml->addWidget(middle, 1);

	// show the add new mixer channel button
	auto newChannelBtn = new QPushButton(embed::getIconPixmap("new_channel"), QString(), this);
	newChannelBtn->setObjectName("newChannelBtn");
	newChannelBtn->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Expanding);
	newChannelBtn->setFixedWidth(mixerChannelSize.width());
	newChannelBtn->setFocusPolicy(Qt::NoFocus);
	connect(newChannelBtn, SIGNAL(clicked()), this, SLOT(addNewChannel()));
	ml->addWidget(newChannelBtn, 0);


	// add the stacked layout for the effect racks of mixer channels
	ml->addWidget(m_racksWidget);

	setCurrentMixerChannel(m_mixerChannelViews[0]);

	updateGeometry();

	auto* mainWindow = getGUI()->mainWindow();

	// timer for updating faders
	connect(mainWindow, &MainWindow::periodicUpdate, this, &MixerView::updateFaders);

	layout()->setSizeConstraint(QLayout::SetMinimumSize);

	// add ourself to workspace
	mainWindow->addWindowedWidget(this);

	parentWidget()->setAttribute(Qt::WA_DeleteOnClose, false);
	parentWidget()->move(5, 310);

	// we want to receive dataChanged-signals in order to update
	setModel(mixer);

	// Custom: every track owns its channel
	m_trackSync = new MixerTrackSync(this);
}


QHBoxLayout* MixerView::layoutFor(int index) const
{
	return index > 0 && m_mixer->mixerChannel(index)->isTrackChannel() ? m_trackChLayout : chLayout;
}

QWidget* MixerView::areaWidgetFor(int index) const
{
	return index > 0 && m_mixer->mixerChannel(index)->isTrackChannel() ? m_trackChannelAreaWidget : m_channelAreaWidget;
}

void MixerView::reorderChannelViews(const std::vector<int>& order)
{
	if (order.size() != static_cast<std::size_t>(m_mixerChannelViews.size())
		|| m_mixerChannelViews.size() != getMixer()->numChannels())
	{
		refreshDisplay();
		return;
	}
	QVector<MixerChannelView*> views(m_mixerChannelViews.size());
	for (std::size_t n = 0; n < order.size(); ++n) { views[n] = m_mixerChannelViews[order[n]]; }
	m_mixerChannelViews = views;

	setUpdatesEnabled(false);
	for (int i = 1; i < m_mixerChannelViews.size(); ++i)
	{
		chLayout->removeWidget(m_mixerChannelViews[i]);
		m_trackChLayout->removeWidget(m_mixerChannelViews[i]);
	}
	for (int i = 1; i < m_mixerChannelViews.size(); ++i)
	{
		m_mixerChannelViews[i]->setChannelIndex(i);
		layoutFor(i)->addWidget(m_mixerChannelViews[i]); // reparents into the right area
	}
	m_channelAreaWidget->adjustSize();
	m_trackChannelAreaWidget->adjustSize();
	for (int i = 0; i < m_mixerChannelViews.size(); ++i) { updateMixerChannel(i); }
	updateMaxChannelSelector();
	setUpdatesEnabled(true);
}


bool MixerView::sendAllowed(int from, int to) const
{
	if (from == to || from < 0 || to < 0) { return false; }
	return MixerTrackSync::sendAllowed(m_mixer->mixerChannel(from), m_mixer->mixerChannel(to));
}




int MixerView::addNewChannel()
{
	// add new mixer channel and redraw the form.
	Mixer * mix = getMixer();

	int newChannelIndex = mix->createChannel();
	m_mixerChannelViews.push_back(new MixerChannelView(m_channelAreaWidget, this, newChannelIndex));
	connectToSoloAndMute(newChannelIndex);
	chLayout->addWidget(m_mixerChannelViews[newChannelIndex]);
	m_racksLayout->addWidget(m_mixerChannelViews[newChannelIndex]->m_effectRackView);

	updateMixerChannel(newChannelIndex);

	updateMaxChannelSelector();

	return newChannelIndex;
}


void MixerView::refreshDisplay()
{
	// delete all views and re-add them
	for (int i = 1; i<m_mixerChannelViews.size(); ++i)
	{
		// First disconnect from the solo/mute models.
		disconnectFromSoloAndMute(i);

		auto * mixerChannelView = m_mixerChannelViews[i];
		chLayout->removeWidget(mixerChannelView);
		m_trackChLayout->removeWidget(mixerChannelView);
		m_racksLayout->removeWidget(mixerChannelView->m_effectRackView);

		delete mixerChannelView;
	}
	m_channelAreaWidget->adjustSize();
	m_trackChannelAreaWidget->adjustSize();

	// re-add the views
	m_mixerChannelViews.resize(getMixer()->numChannels());
	for (int i = 1; i < m_mixerChannelViews.size(); ++i)
	{
		m_mixerChannelViews[i] = new MixerChannelView(areaWidgetFor(i), this, i);
		connectToSoloAndMute(i);

		layoutFor(i)->addWidget(m_mixerChannelViews[i]);
		m_racksLayout->addWidget(m_mixerChannelViews[i]->m_effectRackView);
	}

	// set selected mixer channel to 0
	setCurrentMixerChannel(0);

	// update all mixer lines
	for (int i = 0; i < m_mixerChannelViews.size(); ++i)
	{
		updateMixerChannel(i);
	}

	updateMaxChannelSelector();
}


// update the and max. channel number for every instrument
void MixerView::updateMaxChannelSelector()
{
	const TrackContainer::TrackList& songTracks = Engine::getSong()->tracks();
	const TrackContainer::TrackList& patternStoreTracks = Engine::patternStore()->tracks();

	for (const auto& trackList : {songTracks, patternStoreTracks})
	{
		for (const auto& track : trackList)
		{
			if (track->type() == Track::Type::Instrument)
			{
				auto inst = (InstrumentTrack*)track;
				inst->mixerChannelModel()->setRange(0,
					m_mixerChannelViews.size()-1,1);
			}
			else if (track->type() == Track::Type::Sample)
			{
				auto strk = (SampleTrack*)track;
				strk->mixerChannelModel()->setRange(0,
					m_mixerChannelViews.size()-1,1);
			}
		}
	}
}


void MixerView::saveSettings(QDomDocument& doc, QDomElement& domElement)
{
	MainWindow::saveWidgetState(this, domElement);
}




void MixerView::loadSettings(const QDomElement& domElement)
{
	MainWindow::restoreWidgetState(this, domElement);
}





void MixerView::toggledSolo()
{
	getMixer()->toggledSolo();

	updateAllMixerChannels();
}


void MixerView::toggledMute()
{
	updateAllMixerChannels();
}

Mixer* MixerView::getMixer() const
{
	return m_mixer;
}

void MixerView::updateAllMixerChannels()
{
	for (int i = 0; i < m_mixerChannelViews.size(); ++i)
	{
		m_mixerChannelViews[i]->update();
	}
}

void MixerView::connectToSoloAndMute(int channelIndex)
{
	auto * mixerChannel = getMixer()->mixerChannel(channelIndex);

	connect(&mixerChannel->m_muteModel, &BoolModel::dataChanged, this, &MixerView::toggledMute, Qt::DirectConnection);
	connect(&mixerChannel->m_soloModel, &BoolModel::dataChanged, this, &MixerView::toggledSolo, Qt::DirectConnection);
}

void MixerView::disconnectFromSoloAndMute(int channelIndex)
{
	auto * mixerChannel = getMixer()->mixerChannel(channelIndex);

	disconnect(&mixerChannel->m_muteModel, &BoolModel::dataChanged, this, &MixerView::toggledMute);
	disconnect(&mixerChannel->m_soloModel, &BoolModel::dataChanged, this, &MixerView::toggledSolo);
}


void MixerView::setCurrentMixerChannel(MixerChannelView* channel)
{
	// select
	m_currentMixerChannel = channel;
	// Custom: highlight the tracks routed to this channel in the editors
	// (deferred: the first selection happens while the GUI is still being built)
	QTimer::singleShot(0, [index = channel->channelIndex()] { TrackView::setMixerHighlight(index); });
	m_racksLayout->setCurrentWidget(m_mixerChannelViews[channel->channelIndex()]->m_effectRackView);

	// set up send knob
	for (int i = 0; i < m_mixerChannelViews.size(); ++i)
	{
		updateMixerChannel(i);
	}
}


void MixerView::updateMixerChannel(int index)
{
	const auto mixer = getMixer();

	const auto currentIndex = m_currentMixerChannel->channelIndex();
	const auto thisLine = m_mixerChannelViews[index];
	thisLine->setToolTip(getMixer()->mixerChannel(index)->m_name);

	const auto sendModelCurrentToThis = mixer->channelSendModel(currentIndex, index);
	if (sendModelCurrentToThis == nullptr)
	{
		thisLine->m_sendKnob->setVisible(false);
		thisLine->m_sendArrow->setVisible(false);
	}
	else
	{
		thisLine->m_sendKnob->setVisible(true);
		thisLine->m_sendKnob->setModel(sendModelCurrentToThis);
		thisLine->m_sendArrow->setVisible(true);
	}

	const auto sendModelThisToCurrent = mixer->channelSendModel(index, currentIndex);
	if (sendModelThisToCurrent)
	{
		thisLine->m_receiveArrowOrSendButton->setVisible(true);
		thisLine->m_receiveArrowOrSendButton->setCurrentIndex(thisLine->m_receiveArrowStackedIndex);
	}
	else
	{
		thisLine->m_receiveArrowOrSendButton->setVisible(!mixer->isInfiniteLoop(currentIndex, index)
			&& sendAllowed(currentIndex, index));
		thisLine->m_receiveArrowOrSendButton->setCurrentIndex(thisLine->m_sendButtonStackedIndex);
	}

	thisLine->m_sendButton->updateLightStatus();
	thisLine->m_renameLineEdit->setText(thisLine->elideName(thisLine->mixerChannel()->m_name));
	thisLine->update();
}


void MixerView::deleteChannel(int index)
{
	// can't delete master
	if (index == 0) return;

	// Disconnect from the solo/mute models of the channel we are about to delete
	disconnectFromSoloAndMute(index);

	// remember selected line
	int selLine = m_currentMixerChannel->channelIndex();

	Mixer* mixer = getMixer();
	// in case the deleted channel is soloed or the remaining
	// channels will be left in a muted state
	mixer->clearChannel(index);

	// delete the real channel
	mixer->deleteChannel(index);

	chLayout->removeWidget(m_mixerChannelViews[index]);
	m_trackChLayout->removeWidget(m_mixerChannelViews[index]);
	m_racksLayout->removeWidget(m_mixerChannelViews[index]);
	// delete MixerChannelView later to prevent a crash when deleting from context menu
	m_mixerChannelViews[index]->hide();
	m_mixerChannelViews[index]->deleteLater();
	m_channelAreaWidget->adjustSize();

	// make sure every channel knows what index it is
	for (int i = index + 1; i < m_mixerChannelViews.size(); ++i)
	{
		m_mixerChannelViews[i]->setChannelIndex(i - 1);
	}
	m_mixerChannelViews.remove(index);

	// select the next channel
	if (selLine >= m_mixerChannelViews.size())
	{
		selLine = m_mixerChannelViews.size() - 1;
	}
	setCurrentMixerChannel(selLine);

	updateMaxChannelSelector();
}

void MixerView::deleteUnusedChannels()
{
	Mixer* mix = getMixer();

	// Check all channels except master, delete those with no incoming sends
	for (int i = m_mixerChannelViews.size() - 1; i > 0; --i)
	{
		if (!mix->isChannelInUse(i) && !mix->mixerChannel(i)->isTrackChannel())
		{
			deleteChannel(i);
		}
	}
}

void MixerView::moveChannelLeft(int index)
{
	// can't move master or first channel left or last channel right
	if (index <= 1 || index >= m_mixerChannelViews.size()) { return; }
	// Custom: track channels follow the track order; independent channels stay right of them
	if (m_mixer->mixerChannel(index)->isTrackChannel() || m_mixer->mixerChannel(index - 1)->isTrackChannel()) { return; }

	m_mixer->moveChannelLeft(index);

	const auto layoutIndex = chLayout->indexOf(m_mixerChannelViews[index]);
	assert(layoutIndex >= 1);

	chLayout->removeWidget(m_mixerChannelViews[index]);
	chLayout->insertWidget(layoutIndex - 1, m_mixerChannelViews[index]);

	m_mixerChannelViews[index]->setChannelIndex(index - 1);
	m_mixerChannelViews[index - 1]->setChannelIndex(index);
	std::swap(m_mixerChannelViews[index - 1], m_mixerChannelViews[index]);
}



void MixerView::moveChannelRight(int index)
{
	moveChannelLeft(index + 1);
}


void MixerView::renameChannel(int index)
{
	m_mixerChannelViews[index]->renameChannel();
}



void MixerView::keyPressEvent(QKeyEvent * e)
{
	auto adjustCurrentFader = [this](const Qt::KeyboardModifiers& modifiers, Fader::AdjustmentDirection direction)
	{
		auto* mixerChannel = currentMixerChannel();

		if (mixerChannel)
		{
			mixerChannel->fader()->adjust(modifiers, direction);
		}
	};

	switch(e->key())
	{
		case Qt::Key_Delete:
			// Custom: track channels go away with their track
			if (getMixer()->mixerChannel(m_currentMixerChannel->channelIndex())->isTrackChannel()) { break; }
			deleteChannel(m_currentMixerChannel->channelIndex());
			break;
		case Qt::Key_Left:
			if (e->modifiers() & Qt::AltModifier)
			{
				moveChannelLeft(m_currentMixerChannel->channelIndex());
			}
			else
			{
				// select channel to the left
				setCurrentMixerChannel(m_currentMixerChannel->channelIndex() - 1);
			}
			break;
		case Qt::Key_Right:
			if (e->modifiers() & Qt::AltModifier)
			{
				moveChannelRight(m_currentMixerChannel->channelIndex());
			}
			else
			{
				// select channel to the right
				setCurrentMixerChannel(m_currentMixerChannel->channelIndex() + 1);
			}
			break;
		case Qt::Key_Up:
		case Qt::Key_Plus:
			adjustCurrentFader(e->modifiers(), Fader::AdjustmentDirection::Up);
			break;
		case Qt::Key_Down:
		case Qt::Key_Minus:
			adjustCurrentFader(e->modifiers(), Fader::AdjustmentDirection::Down);
			break;
		case Qt::Key_Insert:
			if (e->modifiers() & Qt::ShiftModifier)
			{
				addNewChannel();
			}
			break;
		case Qt::Key_Enter:
		case Qt::Key_Return:
		case Qt::Key_F2:
			renameChannel(m_currentMixerChannel->channelIndex());
			break;
		default:
			e->ignore();
			break;
	}
}



void MixerView::setCurrentMixerChannel(int channel)
{
	if (channel >= 0 && channel < m_mixerChannelViews.size())
	{
		setCurrentMixerChannel(m_mixerChannelViews[channel]);
	}
}



void MixerView::clear()
{
	for (auto i = m_mixerChannelViews.size() - 1; i > 0; --i) { deleteChannel(i); }
	getMixer()->clearChannel(0);

	m_mixerChannelViews[0]->reset();

	refreshDisplay();
}




void MixerView::updateFaders()
{
	Mixer * m = getMixer();

	for (int i = 0; i < m_mixerChannelViews.size(); ++i)
	{
		const float opl = m_mixerChannelViews[i]->m_fader->getPeak_L();
		const float opr = m_mixerChannelViews[i]->m_fader->getPeak_R();
		const float fallOff = 1.25;
		if (m->mixerChannel(i)->m_peakLeft >= opl/fallOff)
		{
			m_mixerChannelViews[i]->m_fader->setPeak_L(m->mixerChannel(i)->m_peakLeft);
			// Set to -1 so later we'll know if this value has been refreshed yet.
			m->mixerChannel(i)->m_peakLeft = -1;
		}
		else if (m->mixerChannel(i)->m_peakLeft != -1)
		{
			m_mixerChannelViews[i]->m_fader->setPeak_L(opl/fallOff);
		}

		if (m->mixerChannel(i)->m_peakRight >= opr/fallOff)
		{
			m_mixerChannelViews[i]->m_fader->setPeak_R(m->mixerChannel(i)->m_peakRight);
			// Set to -1 so later we'll know if this value has been refreshed yet.
			m->mixerChannel(i)->m_peakRight = -1;
		}
		else if (m->mixerChannel(i)->m_peakRight != -1)
		{
			m_mixerChannelViews[i]->m_fader->setPeak_R(opr/fallOff);
		}
	}
}


} // namespace lmms::gui
