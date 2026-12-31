/*
 * TrackView.cpp - implementation of TrackView class
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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


#include "TrackView.h"

#include <algorithm>

#include <QApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QStyleOption>
#include <QLabel>
#include <QTimer>
#include <QToolButton>


#include "AudioEngine.h"
#include "AutomatableButton.h"
#include "ConfigManager.h"
#include "DataFile.h"
#include "DeprecationHelper.h"
#include "Engine.h"
#include "FadeButton.h"
#include "GroupTrack.h"
#include "StringPairDrag.h"
#include "Track.h"
#include "TrackGrip.h"
#include "PatternEditor.h"
#include "SongEditor.h"
#include "GuiApplication.h"
#include "Mixer.h"
#include "SampleTrack.h"
#include "InstrumentTrack.h"
#include "SampleThumbnailRenderer.h"
#include "SampleClip.h"
#include "TrackLabelButton.h"
#include "TrackContainerView.h"
#include "ClipView.h"


namespace lmms::gui
{

namespace
{
//! Custom: thin handle at the right edge of the track header; dragging it changes the header width of all tracks
class HeaderResizeHandle : public QWidget
{
public:
	explicit HeaderResizeHandle(QWidget* parent) : QWidget(parent)
	{
		setCursor(Qt::SizeHorCursor);
		setToolTip(TrackView::tr("Ziehen: Spurk\xc3\xb6pfe breiter/schmaler, Doppelklick: Standardbreite"));
	}

protected:
	void mousePressEvent(QMouseEvent* event) override
	{
		if (event->button() != Qt::LeftButton) { return; }
		m_startX = event->globalPos().x();
		m_startExtra = TrackView::headerExtraWidth();
		m_dragging = true;
		event->accept();
	}
	void mouseMoveEvent(QMouseEvent* event) override
	{
		if (!m_dragging) { return; }
		TrackView::setHeaderExtraWidth(m_startExtra + event->globalPos().x() - m_startX);
		event->accept();
	}
	void mouseReleaseEvent(QMouseEvent* event) override
	{
		m_dragging = false;
		event->accept();
	}
	void mouseDoubleClickEvent(QMouseEvent* event) override
	{
		TrackView::setHeaderExtraWidth(0);
		event->accept();
	}

private:
	bool m_dragging = false;
	int m_startX = 0;
	int m_startExtra = 0;
};
} // namespace


int TrackView::s_headerExtraWidth = -1;

int TrackView::headerExtraWidth()
{
	if (s_headerExtraWidth < 0)
	{
		s_headerExtraWidth = std::clamp(ConfigManager::inst()->value("ui", "trackheaderextra").toInt(), 0, 400);
	}
	return s_headerExtraWidth;
}

int TrackView::settingsWidgetWidth()
{
	const bool compact = ConfigManager::inst()->value("ui", "compacttrackbuttons").toInt() == 1;
	return (compact ? DEFAULT_SETTINGS_WIDGET_WIDTH_COMPACT : DEFAULT_SETTINGS_WIDGET_WIDTH) + headerExtraWidth();
}

int TrackView::headerWidth()
{
	const bool compact = ConfigManager::inst()->value("ui", "compacttrackbuttons").toInt() == 1;
	return (compact ? TRACK_OP_WIDTH_COMPACT : TRACK_OP_WIDTH) + settingsWidgetWidth() + DRAFTS_COLUMN_WIDTH;
}

void TrackView::setHeaderExtraWidth(int px)
{
	px = std::clamp(px, 0, 400);
	if (px == headerExtraWidth()) { return; }
	s_headerExtraWidth = px;
	ConfigManager::inst()->setValue("ui", "trackheaderextra", QString::number(px));

	auto gui = getGUI();
	if (gui == nullptr) { return; }
	std::vector<TrackContainerView*> editors;
	if (gui->songEditor()) { editors.push_back(gui->songEditor()->m_editor); }
	if (gui->patternEditor()) { editors.push_back(gui->patternEditor()->m_editor); }
	for (auto editor : editors)
	{
		for (auto tv : editor->trackViews())
		{
			tv->applyHeaderWidth();
			tv->resizeEvent(nullptr);
		}
		editor->trackHeadWidthChanged();
	}
}

void TrackView::applyHeaderWidth()
{
	const int delta = headerExtraWidth() - m_appliedHeaderExtra;
	if (delta == 0) { return; }
	auto settings = &m_trackSettingsWidget;
	auto label = settings->findChild<TrackLabelButton*>(QString(), Qt::FindDirectChildrenOnly);
	if (label == nullptr) { return; } // not built yet (applied again from the constructor timer)
	if (settings->layout() == nullptr)
	{
		// absolutely positioned widgets right of the name (e.g. the group color button) move along
		for (auto child : settings->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
		{
			if (child != label && child->x() > label->x()) { child->move(child->x() + delta, child->y()); }
		}
	}
	label->setFixedWidth(label->width() + delta);
	m_appliedHeaderExtra += delta;
	m_trackSettingsWidget.setFixedWidth(settingsWidgetWidth());
}


TrackView::TrackView(Track* track, TrackContainerView* tcv)
	: QWidget(tcv->contentWidget())
	, ModelView(nullptr, this)
	, m_track(track)
	, m_trackContainerView(tcv)
	, m_trackOperationsWidget(this)
	, m_trackSettingsWidget(this)
	, m_draftsColumn(this)
	, m_trackContentWidget(this)
{
	setAutoFillBackground( true );
	QPalette pal;
	pal.setColor( backgroundRole(), QColor( 32, 36, 40 ) );
	setPalette( pal );

	m_trackSettingsWidget.setAutoFillBackground( true );

	auto layout = new QHBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing( 0 );
	layout->addWidget( &m_trackOperationsWidget );
	layout->addWidget( &m_trackSettingsWidget );
	m_draftsColumn.setFixedWidth(DRAFTS_COLUMN_WIDTH);
	auto draftsLayout = new QVBoxLayout(&m_draftsColumn);
	draftsLayout->setContentsMargins(0, 0, 0, 1);
	draftsLayout->setSpacing(0);
	layout->addWidget(&m_draftsColumn);
	layout->addWidget( &m_trackContentWidget, 1 );
	setFixedHeight( m_track->getHeight() );

	resizeEvent( nullptr );

	setAcceptDrops( true );
	// Custom (from upstream #7878): hovering the bottom edge of the header shows the resize cursor
	setMouseTracking(true);
	m_trackSettingsWidget.setMouseTracking(true);
	setAttribute( Qt::WA_DeleteOnClose, true );


	connect( m_track, SIGNAL(destroyedTrack()), this, SLOT(close()));
	connect( m_track,
		SIGNAL(clipAdded(lmms::Clip*)),
			this, SLOT(createClipView(lmms::Clip*)),
			Qt::QueuedConnection );

	connect( &m_track->m_mutedModel, SIGNAL(dataChanged()),
			&m_trackContentWidget, SLOT(update()));

	connect(&m_track->m_mutedModel, SIGNAL(dataChanged()),
			this, SLOT(muteChanged()));

	connect( &m_track->m_soloModel, SIGNAL(dataChanged()),
			m_track, SLOT(toggleSolo()), Qt::DirectConnection );

	connect(m_track, &Track::groupChanged, this, [this] {
		m_trackContainerView->realignTracks();
		groupStateChanged();
	});
	connect(m_track, &Track::collapsedChanged, this, [this] {
		m_trackContainerView->realignTracks();
		applyGroupIndent();
	});
	connect(m_track, &Track::frozenChanged, this, &TrackView::updateFrozenState);
	// Custom: duck badge in the operations widget (members of a group show the group's ducking too)
	connect(m_track, &Track::duckChanged, this, [this] {
		for (auto view : m_trackContainerView->trackViews()) { view->getTrackOperationsWidget()->update(); }
	});
	
	auto trackGrip = m_trackOperationsWidget.getTrackGrip();
	connect(trackGrip, &TrackGrip::grabbed, this, &TrackView::onTrackGripGrabbed);
	connect(trackGrip, &TrackGrip::released, this, &TrackView::onTrackGripReleased);

	// create views for already existing clips
	for (const auto& clip : m_track->m_clips)
	{
		createClipView(clip);
	}

	// Custom: drafts folder for tracks with clips in the song editor
	if (!tcv->fixedClips() && m_track->type() != Track::Type::Group
		&& m_track->type() != Track::Type::HiddenAutomation && !m_track->isFreezeProxy())
	{
		m_trackContentWidget.createDrafts();
	}

	m_trackContainerView->addTrackView( this );

	// Custom: apply the group indent / frozen state once the derived view has created its widgets
	QTimer::singleShot(0, this, &TrackView::applyGroupIndent);
	QTimer::singleShot(0, this, &TrackView::updateFrozenState);
	QTimer::singleShot(0, this, &TrackView::applyHeaderWidth);

	// Custom: drag the right edge of the header to make the name/group area wider
	m_headerResizeHandle = new HeaderResizeHandle(this);
	m_headerResizeHandle->setGeometry(headerWidth() - 3, 0, 6, height());
	m_headerResizeHandle->show();
	m_headerResizeHandle->raise();
}




void TrackView::resizeEvent( QResizeEvent * re )
{
	if( ConfigManager::inst()->value( "ui",
					  "compacttrackbuttons" ).toInt() )
	{
		m_trackOperationsWidget.setFixedSize( TRACK_OP_WIDTH_COMPACT, height() - 1 );
	}
	else
	{
		m_trackOperationsWidget.setFixedSize( TRACK_OP_WIDTH, height() - 1 );
	}
	m_trackSettingsWidget.setFixedSize(settingsWidgetWidth(), height() - 1);
	if (m_headerResizeHandle)
	{
		m_headerResizeHandle->setGeometry(headerWidth() - 3, 0, 6, height());
		m_headerResizeHandle->raise();
	}

	m_trackContentWidget.setFixedHeight( height() );
	if (m_groupIndentBar) { m_groupIndentBar->setFixedHeight(m_trackSettingsWidget.height()); }
	if (m_frozenOverlay) { m_frozenOverlay->setGeometry(0, 0, m_trackContentWidget.width(), height()); }
}




void TrackView::update()
{
	m_trackContentWidget.update();
	if( !m_trackContainerView->fixedClips() )
	{
		m_trackContentWidget.changePosition();
	}
	QWidget::update();
}




QMenu * TrackView::createMixerMenu(QString title, QString newMixerLabel)
{
	Q_UNUSED(title)
	Q_UNUSED(newMixerLabel)
	return nullptr;
}




bool TrackView::close()
{
	m_trackContainerView->removeTrackView( this );
	return QWidget::close();
}




void TrackView::modelChanged()
{
	m_track = castModel<Track>();
	Q_ASSERT( m_track != nullptr );
	connect( m_track, SIGNAL(destroyedTrack()), this, SLOT(close()));
	m_trackOperationsWidget.m_muteBtn->setModel( &m_track->m_mutedModel );
	m_trackOperationsWidget.m_soloBtn->setModel( &m_track->m_soloModel );
	ModelView::modelChanged();
	setFixedHeight( m_track->getHeight() );
}




void TrackView::dragEnterEvent( QDragEnterEvent * dee )
{
	StringPairDrag::processDragEnterEvent( dee, "track_" +
					QString::number( static_cast<int>(m_track->type()) ) );
}




void TrackView::dropEvent( QDropEvent * de )
{
	QString type = StringPairDrag::decodeKey( de );
	QString value = StringPairDrag::decodeValue( de );
	if( type == ( "track_" + QString::number( static_cast<int>(m_track->type()) ) ) )
	{
		// value contains our XML-data so simply create a
		// DataFile which does the rest for us...
		DataFile dataFile( value.toUtf8() );
		Engine::audioEngine()->requestChangeInModel();
		m_track->restoreState( dataFile.content().firstChild().toElement() );
		Engine::audioEngine()->doneChangeInModel();
		de->accept();
	}
}




void TrackView::mousePressEvent( QMouseEvent * me )
{
	const auto pos = position(me);

	// If previously dragged too small, restore on shift-leftclick
	if( height() < DEFAULT_TRACK_HEIGHT &&
		me->modifiers() & Qt::ShiftModifier &&
		me->button() == Qt::LeftButton )
	{
		setFixedHeight( DEFAULT_TRACK_HEIGHT );
		m_track->setHeight( DEFAULT_TRACK_HEIGHT );
	}


	int widgetTotal = headerWidth();
	if (m_trackContainerView->allowRubberband() == true  && pos.x() > widgetTotal)
	{
		QWidget::mousePressEvent( me );
	}
	else if( me->button() == Qt::LeftButton )
	{
		if (isOnBottomEdge(pos, widgetTotal))
		{
			// Custom (from upstream #7878): drag the bottom edge of the header to change the height
			m_action = Action::Resize;
			QApplication::setOverrideCursor(Qt::SizeVerCursor);
		}
		else if( me->modifiers() & Qt::ShiftModifier )
		{
			m_action = Action::Resize;
			QCursor::setPos(mapToGlobal(QPoint(pos.x(), height())));
			QApplication::setOverrideCursor(Qt::SizeVerCursor);
		}

		me->accept();
	}
	else
	{
		QWidget::mousePressEvent( me );
	}
}




void TrackView::mouseMoveEvent( QMouseEvent * me )
{
	const auto pos = position(me);

	int widgetTotal = headerWidth();
	if (m_trackContainerView->allowRubberband() == true && pos.x() > widgetTotal)
	{
		QWidget::mouseMoveEvent( me );
	}
	else if( m_action == Action::Move )
	{
		// look which track-widget the mouse-cursor is over
		const int yPos =
			m_trackContainerView->contentWidget()->mapFromGlobal(globalPosition(me)).y();
		const TrackView * trackAtY = m_trackContainerView->trackViewAt( yPos );

		// debug code
		//	qDebug( "y position %d", yPos );

		// a track-widget not equal to ourself?
		if( trackAtY != nullptr && trackAtY != this )
		{
			// then move us up/down there!
			if (pos.y() < 0)
			{
				m_trackContainerView->moveTrackViewUp( this );
			}
			else
			{
				m_trackContainerView->moveTrackViewDown( this );
			}
		}
	}
	else if( m_action == Action::Resize )
	{
		resizeToHeight(pos.y());
	}
	else if (m_action == Action::None)
	{
		// Custom (from upstream #7878)
		if (isOnBottomEdge(pos, widgetTotal)) { setCursor(Qt::SizeVerCursor); }
		else { unsetCursor(); }
	}

	if( height() < DEFAULT_TRACK_HEIGHT )
	{
		setToolTip(m_track->m_name);
	}
}



void TrackView::mouseReleaseEvent( QMouseEvent * me )
{
	m_action = Action::None;
	while( QApplication::overrideCursor() != nullptr )
	{
		QApplication::restoreOverrideCursor();
	}
	m_trackOperationsWidget.update();

	QWidget::mouseReleaseEvent( me );
}

bool TrackView::isOnBottomEdge(const QPoint& pos, int headerWidth) const
{
	return pos.x() >= 0 && pos.x() <= headerWidth && pos.y() > height() - ResizeGripWidth && pos.y() <= height();
}

void TrackView::leaveEvent(QEvent* e)
{
	if (m_action == Action::None) { unsetCursor(); }
	QWidget::leaveEvent(e);
}

void TrackView::wheelEvent(QWheelEvent* we)
{
	// Note: we add the values because one of them will be 0. If the alt modifier
	// is pressed x is non-zero and otherwise y.
	const int deltaY = we->angleDelta().x() + we->angleDelta().y();
	if (deltaY == 0)
	{
		we->ignore();
		return;
	}
	int const direction = deltaY < 0 ? -1 : 1;

	auto const modKeys = we->modifiers();
	int stepSize = modKeys == (Qt::ControlModifier | Qt::AltModifier) ? 1 : modKeys == (Qt::ShiftModifier | Qt::AltModifier) ? 5 : 0;

	if (stepSize != 0)
	{
		resizeToHeight(height() + stepSize * direction);
		we->accept();
		return;
	}
	we->ignore();
}




void TrackView::paintEvent( QPaintEvent * pe )
{
	QStyleOption opt;
	opt.initFrom( this );
	QPainter p( this );
	style()->drawPrimitive( QStyle::PE_Widget, &opt, &p, this );
}




void TrackView::createClipView( Clip * clip )
{
	ClipView * tv = clip->createView( this );
	if( clip->getSelectViewOnCreate() == true )
	{
		tv->setSelected( true );
	}
	clip->selectViewOnCreate( false );
	// Custom: keep the frozen/muted overlay above new clips
	if (m_frozenOverlay && m_frozenOverlay->isVisible()) { m_frozenOverlay->raise(); }
}




void TrackView::muteChanged()
{
	FadeButton * indicator = getActivityIndicator();
	if (indicator) { setIndicatorMute(indicator, m_track->isMuted()); }
	updateFrozenState();
	// children (e.g. automation tracks) follow the mute state of this track
	for (auto tv : m_trackContainerView->trackViews())
	{
		if (tv != this && tv->getTrack()->parentTrack() == m_track) { tv->muteChanged(); }
	}
}




void TrackView::applyGroupIndent()
{
	constexpr int IndentStep = 18;
	const auto parent = m_track->parentTrack();
	const int depth = m_track->treeDepth();
	// tracks with children (e.g. instruments with automation tracks) get a fold arrow; groups have their own
	const bool showFold = m_track->type() != Track::Type::Group && m_track->hasChildTracks();
	const int indent = depth * IndentStep + (showFold ? IndentStep : 0);
	auto settings = &m_trackSettingsWidget;

	// The derived view builds its widgets after the TrackView constructor; wait until they exist
	auto children = settings->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly);
	children.removeAll(m_groupIndentBar);
	children.removeAll(m_foldButton);
	const bool settingsBuilt = settings->layout() != nullptr || !children.isEmpty();
	if (indent != m_groupIndent && settingsBuilt)
	{
		const int delta = indent - m_groupIndent;
		if (auto layout = settings->layout())
		{
			auto margins = layout->contentsMargins();
			margins.setLeft(margins.left() + delta);
			layout->setContentsMargins(margins);
		}
		else
		{
			for (auto child : children) { child->move(child->x() + delta, child->y()); }
		}
		// keep everything inside the fixed settings width: shrink the name button
		if (auto label = settings->findChild<TrackLabelButton*>(QString(), Qt::FindDirectChildrenOnly))
		{
			if (label->width() - delta > 2 * IndentStep) { label->setFixedWidth(label->width() - delta); }
		}
		m_groupIndent = indent;
	}

	if (parent != nullptr)
	{
		if (m_groupIndentBar == nullptr)
		{
			m_groupIndentBar = new QWidget(settings);
			m_groupIndentBar->setAutoFillBackground(true);
		}
		QColor color = parent->color().value_or(ClipView::groupColorOf(m_track).value_or(palette().color(QPalette::Highlight)));
		if (parent->isMuted()) { color = color.darker(200); }
		QPalette pal = m_groupIndentBar->palette();
		pal.setColor(QPalette::Window, color);
		m_groupIndentBar->setPalette(pal);
		m_groupIndentBar->setGeometry(depth * IndentStep - 8, 0, 4, settings->height());
		m_groupIndentBar->show();
		m_groupIndentBar->raise();
	}
	else if (m_groupIndentBar != nullptr)
	{
		m_groupIndentBar->hide();
	}

	if (showFold)
	{
		if (m_foldButton == nullptr)
		{
			m_foldButton = new QToolButton(settings);
			m_foldButton->setAutoRaise(true);
			m_foldButton->setFocusPolicy(Qt::NoFocus);
			m_foldButton->setToolTip(tr("Automationsspuren ein-/ausklappen"));
			connect(m_foldButton, &QToolButton::clicked, this, [this] { m_track->setCollapsed(!m_track->isCollapsed()); });
		}
		m_foldButton->setArrowType(m_track->isCollapsed() ? Qt::RightArrow : Qt::DownArrow);
		m_foldButton->setGeometry(depth * IndentStep, (settings->height() - 22) / 2, 16, 22);
		m_foldButton->show();
		m_foldButton->raise();
	}
	else if (m_foldButton != nullptr)
	{
		m_foldButton->hide();
	}
}




namespace
{
//! Custom: drawn over the clips – frozen tracks show their rendered audio, muted tracks get a hatch texture
class TrackStateOverlay : public QWidget
{
public:
	TrackStateOverlay(TrackView* trackView, QWidget* parent) : QWidget(parent), m_trackView(trackView)
	{
		setAttribute(Qt::WA_TransparentForMouseEvents);
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		auto track = m_trackView->getTrack();

		if (track->isFrozen())
		{
			p.fillRect(rect(), QColor(40, 70, 110, 200));
			// waveform of the frozen audio
			if (auto proxy = track->freezeProxy(); proxy != nullptr && !proxy->getClips().empty())
			{
				if (auto clip = dynamic_cast<SampleClip*>(proxy->getClips().front());
					clip != nullptr && clip->sample().sampleSize() > 0 && clip->sampleThumbnailCache() != nullptr)
				{
					auto tcv = m_trackView->trackContainerView();
					const double pxPerTick = tcv->pixelsPerBar() / TimePos::ticksPerBar();
					const double x = (clip->startPosition() - tcv->currentPosition()) * pxPerTick;
					const double w = clip->sampleLength() * pxPerTick;
					p.setPen(QColor(160, 205, 255));
					const auto param = SampleThumbnailRenderer::VisualizationParameters{
						.cache = clip->sampleThumbnailCache(),
						.rect = QRectF(x, 3, w, height() - 6),
						.amplification = clip->sample().amplification(),
						.reversed = clip->sample().reversed()
					};
					SampleThumbnailRenderer::visualize(p, param);
				}
			}
			p.setPen(QColor(216, 236, 255));
			QFont f = font();
			f.setBold(true);
			f.setPointSizeF(std::max(7.0, f.pointSizeF() * 0.85));
			p.setFont(f);
			p.drawText(rect().adjusted(6, 2, -6, -2), Qt::AlignLeft | Qt::AlignTop, TrackView::tr("EINGEFROREN"));
		}

		if (track->isMuted())
		{
			// same diagonal texture as the virtual loop part of clips
			p.fillRect(rect(), QColor(0, 0, 0, 90));
			p.fillRect(rect(), QBrush(QColor(255, 255, 255, 40), Qt::BDiagPattern));
		}

	}

private:
	TrackView* m_trackView;
};
} // namespace




int TrackView::s_highlightedMixerChannel = -1;

void TrackView::setMixerHighlight(int channel)
{
	s_highlightedMixerChannel = channel > 0 ? channel : -1;
	// the mixer may select a channel while the editors are still being created
	if (getGUI() == nullptr || getGUI()->songEditor() == nullptr || getGUI()->patternEditor() == nullptr) { return; }
	for (auto editor : {static_cast<TrackContainerView*>(getGUI()->songEditor()->m_editor),
		static_cast<TrackContainerView*>(getGUI()->patternEditor()->m_editor)})
	{
		for (auto tv : editor->trackViews()) { tv->updateFrozenState(); }
	}
}




void TrackView::updateFrozenState()
{
	const bool frozen = m_track->isFrozen();
	const bool muted = m_track->isMuted();

	// mixer channel of instrument / sample tracks (for the mixer highlight)
	IntModel* mixerChannel = nullptr;
	if (auto it = dynamic_cast<InstrumentTrack*>(m_track)) { mixerChannel = it->mixerChannelModel(); }
	else if (auto st = dynamic_cast<SampleTrack*>(m_track)) { mixerChannel = st->mixerChannelModel(); }
	if (mixerChannel && !m_mixerChannelConnected)
	{
		connect(mixerChannel, &IntModel::dataChanged, this, &TrackView::updateFrozenState);
		m_mixerChannelConnected = true;
	}
	const bool highlighted = mixerChannel && s_highlightedMixerChannel > 0
		&& mixerChannel->value() == s_highlightedMixerChannel;

	// no clip editing while frozen
	m_trackContentWidget.setEnabled(!frozen);

	// the whole track row is tinted when frozen
	QPalette pal = palette();
	if (highlighted)
	{
		// channel color from the mixer if set, otherwise amber
		QColor color(150, 120, 40);
		if (auto channel = Engine::mixer()->mixerChannel(s_highlightedMixerChannel); channel && channel->color().has_value())
		{
			color = channel->color().value().darker(160);
		}
		pal.setColor(QPalette::Window, color);
	}
	if (frozen) { pal.setColor(QPalette::Window, QColor(44, 74, 110)); }
	if (m_track->type() != Track::Type::Group) { m_trackSettingsWidget.setPalette(pal); }
	m_trackOperationsWidget.setPalette(pal);
	m_trackOperationsWidget.update();

	if (frozen || muted)
	{
		if (m_frozenOverlay == nullptr)
		{
			m_frozenOverlay = new TrackStateOverlay(this, &m_trackContentWidget);
			connect(m_trackContainerView, &TrackContainerView::positionChanged, m_frozenOverlay, qOverload<>(&QWidget::update));
		}
		m_frozenOverlay->setGeometry(0, 0, m_trackContentWidget.width(), height());
		m_frozenOverlay->show();
		m_frozenOverlay->raise();
		m_frozenOverlay->update();
	}
	else if (m_frozenOverlay != nullptr)
	{
		m_frozenOverlay->hide();
	}
}




void TrackView::groupStateChanged()
{
	applyGroupIndent();
	muteChanged();
	m_trackContentWidget.update();
	m_trackOperationsWidget.update();
	for (auto w : m_trackOperationsWidget.findChildren<QWidget*>()) { w->update(); }
}


void TrackView::onTrackGripGrabbed()
{
	m_action = Action::Move;
	m_dragStartIndex = m_trackContainerView->trackViews().indexOf(this);
}

void TrackView::onTrackGripReleased()
{
	m_action = Action::None;
	// Custom: dropping a track inside/outside a group block joins/leaves that group
	// (only if it was actually moved, a plain click on the grip changes nothing)
	if (m_trackContainerView->trackViews().indexOf(this) != m_dragStartIndex)
	{
		m_trackContainerView->adoptGroupFromPosition(this);
	}
	// Custom: keep group members directly below their group
	m_trackContainerView->regroupTrackViews();
}



void TrackView::setIndicatorMute(FadeButton* indicator, bool muted)
{
	indicator->setMuted(muted);
}


void TrackView::resizeToHeight(int h)
{
	setFixedHeight(qMax<int>(h, MINIMAL_TRACK_HEIGHT));
	m_trackContainerView->realignTracks();
	m_track->setHeight(height());
}


} // namespace lmms::gui
