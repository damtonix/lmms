/*
 * ClipView.cpp - implementation of ClipView class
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

#include "ClipView.h"

#include <QUuid>

#include <set>
#include <cassert>

#include <algorithm>

#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>

#include "AutomationClip.h"
#include "Clipboard.h"
#include "ColorChooser.h"
#include "DataFile.h"
#include "DeprecationHelper.h"
#include "Engine.h"
#include "embed.h"
#include "GroupTrack.h"
#include "GuiApplication.h"
#include "KeyboardShortcuts.h"
#include "lmms_math.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "MidiClipView.h"
#include "PatternClip.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "SongEditor.h"
#include "StringPairDrag.h"
#include "TrackDrafts.h"
#include "TextFloat.h"
#include "TrackContainer.h"
#include "TrackContainerView.h"
#include "TrackView.h"

namespace lmms::gui
{


//! @brief The default width of the resize grip in pixels
constexpr int RESIZE_GRIP_WIDTH = 8;

//! @brief The maximum fraction of the clip width that the resize grip is allowed to take up
constexpr float RESIZE_GRIP_MAX_WIDTH_FRACTION = 0.1f;

TextFloat* ClipView::s_textFloat = nullptr;

ClipView::ClipView( Clip * clip,
							TrackView * tv ) :
	selectableObject( tv->getTrackContentWidget() ),
	ModelView( nullptr, this ),
	m_trackView( tv ),
	m_initialClipPos( TimePos(0) ),
	m_initialClipEnd( TimePos(0) ),
	m_clip( clip ),
	m_action( Action::None ),
	m_initialMousePos( QPoint( 0, 0 ) ),
	m_initialMouseGlobalPos( QPoint( 0, 0 ) ),
	m_initialOffsets( QVector<TimePos>() ),
	m_hint( nullptr ),
	m_mutedColor( 0, 0, 0 ),
	m_mutedBackgroundColor( 0, 0, 0 ),
	m_selectedColor( 0, 0, 0 ),
	m_textColor( 0, 0, 0 ),
	m_textShadowColor( 0, 0, 0 ),
	m_patternClipBackground( 0, 0, 0 ),
	m_gradient( true ),
	m_markerColor(0, 0, 0),
	m_needsUpdate( true )
{
	if( s_textFloat == nullptr )
	{
		s_textFloat = new TextFloat;
		s_textFloat->setPixmap( embed::getIconPixmap( "clock" ) );
	}

	setAttribute( Qt::WA_DeleteOnClose, true );
	setFocusPolicy( Qt::StrongFocus );
	setCursor(Qt::PointingHandCursor);
	move( 0, 0 );
	show();

	setFixedHeight( tv->getTrackContentWidget()->height() - 1);
	setAcceptDrops( true );
	setMouseTracking( true );

	connect( m_clip, SIGNAL(lengthChanged()),
			this, SLOT(updateLength()));
	connect(getGUI()->songEditor()->m_editor, &SongEditor::pixelsPerBarChanged, this, &ClipView::updateLength);
	connect( m_clip, SIGNAL(positionChanged()),
			this, SLOT(updatePosition()));
	connect( m_clip, SIGNAL(destroyedClip()), this, SLOT(close()));
	setModel( m_clip );
	connect(m_clip, SIGNAL(colorChanged()), this, SLOT(update()));

	connect(m_trackView->getTrack(), &Track::colorChanged, this, [this]
	{
		// redraw if clip uses track color
		if (!m_clip->color().has_value()) { update(); }
	});

	m_trackView->getTrackContentWidget()->addClipView( this );
	updateLength();
	updatePosition();
}




ClipView::~ClipView()
{
	delete m_hint;
	// we have to give our track-container the focus because otherwise the
	// op-buttons of our track-widgets could become focus and when the user
	// presses space for playing song, just one of these buttons is pressed
	// which results in unwanted effects
	m_trackView->trackContainerView()->setFocus();
}


void ClipView::update()
{
	if( fixedClips() )
	{
		updateLength();
	}
	m_needsUpdate = true;
	selectableObject::update();
}



bool ClipView::fixedClips()
{
	return m_trackView->trackContainerView()->fixedClips();
}




bool ClipView::close()
{
	m_trackView->getTrackContentWidget()->removeClipView( this );
	return QWidget::close();
}




void ClipView::remove()
{
	m_trackView->getTrack()->addJournalCheckPoint();

	// delete ourself
	close();

	if (m_clip->getTrack())
	{
		auto guard = Engine::audioEngine()->requestChangesGuard();
		m_clip->getTrack()->removeClip(m_clip);
	}

	// TODO: Clip::~Clip should not be responsible for removing the Clip from the Track.
	// One would expect that a call to Track::removeClip would already do that for you, as well
	// as actually deleting the Clip with the deleteLater function. That being said, it shouldn't
	// be possible to make a Clip without a Track (i.e., Clip::getTrack is never nullptr).
	m_clip->deleteLater();

	m_trackView->update();
}




void ClipView::updateLength()
{
	if( fixedClips() )
	{
		setFixedWidth( parentWidget()->width() );
	}
	else
	{
		// this std::max function is needed for clips that do not start or end on the beat, otherwise, they "disappear" when zooming to min 
		// 3 is the minimum width needed to make a clip visible
		setFixedWidth(std::max(static_cast<int>(m_clip->length() * pixelsPerBar() / TimePos::ticksPerBar() + 1), 3));
	}
	m_trackView->trackContainerView()->update();
}




void ClipView::updatePosition()
{
	m_trackView->getTrackContentWidget()->changePosition();
	// moving a Clip can result in change of song-length etc.,
	// therefore we update the track-container
	m_trackView->trackContainerView()->update();
}

void ClipView::selectColor()
{
	// Get a color from the user
	const auto newColor = ColorChooser{this}
		.withPalette(ColorChooser::Palette::Track)
		->getColor(m_clip->color().value_or(palette().window().color()));
	if (newColor.isValid()) { setColor(newColor); }
}

void ClipView::randomizeColor()
{
	setColor(ColorChooser::getPalette(ColorChooser::Palette::Mixer)[fastRand(48)]);
}

void ClipView::resetColor()
{
	setColor(std::nullopt);
}

void ClipView::setColor(const std::optional<QColor>& color)
{
	std::set<Track*> journaledTracks;

	auto selectedClips = getClickedClips();
	for (auto clipv : selectedClips)
	{
		auto clip = clipv->getClip();
		auto track = clip->getTrack();

		// TODO journal whole Song or group of clips instead of one journal entry for each track

		// If only one clip changed, store that in the journal
		if (selectedClips.length() == 1)
		{
			clip->addJournalCheckPoint();
		}
		// If multiple clips changed, store whole Track in the journal
		// Check if track has been journaled already by trying to add it to the set
		else if (journaledTracks.insert(track).second)
		{
			track->addJournalCheckPoint();
		}

		clip->setColor(color);
		clipv->update();
	}

	Engine::getSong()->setModified();
}



int ClipView::resizeGripWidth() const
{
	const int clipWidth = m_clip->length() * pixelsPerBar() / TimePos::ticksPerBar();
	return std::clamp(static_cast<int>(std::round(RESIZE_GRIP_MAX_WIDTH_FRACTION * clipWidth)), 1, RESIZE_GRIP_WIDTH);
}



void ClipView::dragEnterEvent( QDragEnterEvent * dee )
{
	TrackContentWidget * tcw = getTrackView()->getTrackContentWidget();
	TimePos clipPos{m_clip->startPosition()};

	if( tcw->canPasteSelection( clipPos, dee ) == false )
	{
		dee->ignore();
	}
	else
	{
		StringPairDrag::processDragEnterEvent( dee, "clip_" +
					QString::number( static_cast<int>(m_clip->getTrack()->type()) ) );
	}
}




void ClipView::dropEvent( QDropEvent * de )
{
	QString type = StringPairDrag::decodeKey( de );
	QString value = StringPairDrag::decodeValue( de );

	// Track must be the same type to paste into
	if( type != ( "clip_" + QString::number( static_cast<int>(m_clip->getTrack()->type()) ) ) )
	{
		return;
	}

	// Defer to rubberband paste if we're in that mode
	if( m_trackView->trackContainerView()->allowRubberband() == true )
	{
		TrackContentWidget * tcw = getTrackView()->getTrackContentWidget();
		TimePos clipPos{m_clip->startPosition()};

		if( tcw->pasteSelection( clipPos, de ) == true )
		{
			de->accept();
		}
		return;
	}

	// Don't allow pasting a clip into itself.
	QObject* qwSource = de->source();
	if( qwSource != nullptr &&
	    dynamic_cast<ClipView *>( qwSource ) == this )
	{
		return;
	}

	// Copy state into existing clip
	DataFile dataFile( value.toUtf8() );
	TimePos pos = m_clip->startPosition();
	QDomElement clips = dataFile.content().firstChildElement("clips");
	m_clip->restoreState( clips.firstChildElement().firstChildElement() );
	m_clip->movePosition( pos );
	AutomationClip::resolveAllIDs();
	de->accept();
}




void ClipView::updateCursor(QMouseEvent * me)
{
	const auto posX = position(me).x();

	// If we are at the edges, use the resize cursor
	if (!me->buttons() && m_clip->manuallyResizable() && !fixedClips()
		&& ((posX >= width() - resizeGripWidth()) || (!isSelected() && posX < resizeGripWidth())))
	{
		setCursor(Qt::SizeHorCursor);
	}
	// If we are in the middle on knife mode, use the knife cursor
	else if (m_trackView->trackContainerView()->knifeMode() && !isSelected())
	{
		setCursor(Qt::SplitHCursor);
	}
	// If we are in the middle in any other mode, use the hand cursor
	else { setCursor(Qt::PointingHandCursor); }
}




DataFile ClipView::createClipDataFiles(
    				const QVector<ClipView *> & clipViews) const
{
	Track * t = m_trackView->getTrack();
	TrackContainer * tc = t->trackContainer();
	DataFile dataFile( DataFile::Type::DragNDropData );
	QDomElement clipParent = dataFile.createElement("clips");

	for (const auto& clipView : clipViews)
	{
		// Insert into the dom under the "clips" element
		Track* clipTrack = clipView->m_trackView->getTrack();
		const auto trackIt = std::ranges::find(tc->tracks(), clipTrack);
		assert(trackIt != tc->tracks().end());
		int trackIndex = std::distance(tc->tracks().begin(), trackIt);
		QDomElement clipElement = dataFile.createElement("clip");
		clipElement.setAttribute( "trackIndex", trackIndex );
		clipElement.setAttribute( "trackType", static_cast<int>(clipTrack->type()) );
		clipElement.setAttribute( "trackName", clipTrack->name() );
		clipView->m_clip->saveState(dataFile, clipElement);
		clipParent.appendChild( clipElement );
	}

	dataFile.content().appendChild( clipParent );

	// Custom: automation clips on the automation tracks below an instrument travel with its copied clips
	// (those starting inside a copied clip; pasted only where the owning instrument clip lands on the same track)
	{
		std::set<const Clip*> copied;
		for (const auto& clipView : clipViews) { copied.insert(clipView->m_clip); }
		std::set<const Clip*> added;
		QDomElement companions = dataFile.createElement("companions");
		for (int ownerIndex = 0; ownerIndex < clipViews.size(); ++ownerIndex)
		{
			const Clip* owner = clipViews[ownerIndex]->m_clip;
			Track* ownerTrack = clipViews[ownerIndex]->m_trackView->getTrack();
			if (ownerTrack->type() != Track::Type::Instrument) { continue; }
			const TimePos begin = owner->startPosition();
			const TimePos end = owner->endPosition();
			for (Track* child : ownerTrack->childTracks())
			{
				if (child->type() != Track::Type::Automation) { continue; }
				for (const Clip* autoClip : child->getClips())
				{
					if (copied.count(autoClip) || added.count(autoClip)) { continue; }
					if (autoClip->startPosition() < begin || autoClip->startPosition() >= end) { continue; }
					added.insert(autoClip);
					QDomElement element = dataFile.createElement("companion");
					element.setAttribute("owner", ownerIndex);
					element.setAttribute("trackUid", child->uid());
					const_cast<Clip*>(autoClip)->saveState(dataFile, element);
					companions.appendChild(element);
				}
			}
		}
		if (companions.hasChildNodes()) { dataFile.content().appendChild(companions); }
	}

	// Add extra metadata needed for calculations later

	const auto initialTrackIt = std::ranges::find(tc->tracks(), t);
	if (initialTrackIt == tc->tracks().end())
	{
		printf("Failed to find selected track in the TrackContainer.\n");
		return dataFile;
	}

	const int initialTrackIndex = std::distance(tc->tracks().begin(), initialTrackIt);
	QDomElement metadata = dataFile.createElement( "copyMetadata" );
	// initialTrackIndex is the index of the track that was touched
	metadata.setAttribute( "initialTrackIndex", initialTrackIndex );
	metadata.setAttribute( "trackContainerId", tc->id() );
	// grabbedClipPos is the pos of the bar containing the Clip we grabbed
	metadata.setAttribute( "grabbedClipPos", m_clip->startPosition() );

	dataFile.content().appendChild( metadata );

	return dataFile;
}

void ClipView::paintLinkMarker(QPainter& painter)
{
	if (m_clip->linkGroupSize() < 2 || width() < 24) { return; }
	painter.save();
	painter.setRenderHint(QPainter::Antialiasing);
	const QRectF box(width() - 19, 2, 16, 11);
	painter.setPen(Qt::NoPen);
	painter.setBrush(textBackgroundColor());
	painter.drawRoundedRect(box, 2, 2);
	// two chain links
	painter.setPen(QPen(textColor(), 1.3));
	painter.setBrush(Qt::NoBrush);
	painter.drawRoundedRect(QRectF(box.left() + 2, box.top() + 3, 7, 5), 2.5, 2.5);
	painter.drawRoundedRect(QRectF(box.left() + 7, box.top() + 3, 7, 5), 2.5, 2.5);
	painter.restore();
}


void ClipView::paintTextLabel(QString const & text, QPainter & painter)
{
	if (text.trimmed() == "")
	{
		return;
	}

	painter.setRenderHint( QPainter::TextAntialiasing );

	QFont labelFont = this->font();
	labelFont.setHintingPreference( QFont::PreferFullHinting );
	painter.setFont( labelFont );

	const int textTop = BORDER_WIDTH + 1;
	const int textLeft = BORDER_WIDTH + 3;

	QFontMetrics fontMetrics(labelFont);
	QString elidedClipName = fontMetrics.elidedText(text, Qt::ElideMiddle, width() - 2 * textLeft);

	if (elidedClipName.length() < 2)
	{
		elidedClipName = text.trimmed();
	}

	painter.fillRect(QRect(0, 0, fontMetrics.horizontalAdvance(elidedClipName) + 8, fontMetrics.height() + 2 * textTop), textBackgroundColor());

	int const finalTextTop = textTop + fontMetrics.ascent();
	painter.setPen(textShadowColor());
	painter.drawText( textLeft + 1, finalTextTop + 1, elidedClipName );
	painter.setPen( textColor() );
	painter.drawText( textLeft, finalTextTop, elidedClipName );
}

void ClipView::mousePressEvent( QMouseEvent * me )
{
	const auto pos = position(me);

	// Right now, active is only used on right/mid clicks actions, so we use a ternary operator
	// to avoid the overhead of calling getClickedClips when it's not used
	auto active = me->button() == Qt::LeftButton
		? QVector<ClipView *>()
		: getClickedClips();

	setInitialPos(pos);
	setInitialOffsets();
	if( !fixedClips() && me->button() == Qt::LeftButton )
	{
		const bool knifeMode = m_trackView->trackContainerView()->knifeMode();

		if (me->modifiers() & KBD_COPY_MODIFIER && !knifeMode)
		{
			if( isSelected() )
			{
				m_action = Action::CopySelection;
			}
			else
			{
				m_action = Action::ToggleSelected;
			}
		}
		else
		{
			if (isSelected() && m_clip->manuallyResizable() && !knifeMode
				&& pos.x() >= width() - resizeGripWidth())
			{
				// Custom: right edge of a selected clip resizes / loops all selected clips together
				m_action = Action::Resize;
				setCursor(Qt::SizeHorCursor);
				setupResizeGroup(true);
				s_textFloat->setTitle(tr("Current length"));
				s_textFloat->setText(tr("%1 Blöcke").arg(m_resizeGroup.size()));
				s_textFloat->moveGlobal(this, QPoint(width() + 2, height() + 2));
				s_textFloat->show();
			}
			else if( isSelected() )
			{
				m_action = Action::MoveSelection;
				QVector<ClipView*> moved;
				for (const auto object : m_trackView->trackContainerView()->selectedObjects())
				{
					if (auto clipView = dynamic_cast<ClipView*>(object)) { moved.push_back(clipView); }
				}
				collectMoveCompanions(moved);
			}
			else
			{
				getGUI()->songEditor()->m_editor->selectAllClips( false );
				m_clip->addJournalCheckPoint();

				// Action::Move, Action::Resize and Action::ResizeLeft
				// Action::Split action doesn't disable Clip journalling
				if (m_action == Action::Move || m_action == Action::Resize || m_action == Action::ResizeLeft)
				{
					m_clip->setJournalling(false);
				}

				setInitialPos(pos);
				setInitialOffsets();

				if (!m_clip->manuallyResizable() && !knifeMode)
				{	// Always move clips that can't be manually resized
					m_action = Action::Move;
					setCursor( Qt::SizeAllCursor );
				}
				else if (pos.x() >= width() - resizeGripWidth())
				{
					m_action = Action::Resize;
					setCursor( Qt::SizeHorCursor );
					setupResizeGroup(false);
				}
				else if (pos.x() < resizeGripWidth())
				{
					m_action = Action::ResizeLeft;
					setCursor( Qt::SizeHorCursor );
				}
				else if (knifeMode)
				{
					m_action = Action::Split;
					setCursor(Qt::SplitHCursor);
					setMarkerPos( knifeMarkerPos( me ) );
					setMarkerEnabled( true );
					update();
				}
				else
				{
					m_action = Action::Move;
					setCursor( Qt::SizeAllCursor );
				}

				if (m_action == Action::Move) { collectMoveCompanions({this}); } // Custom
				else { m_moveCompanions.clear(); }

				if( m_action == Action::Move )
				{
					s_textFloat->setTitle( tr( "Current position" ) );
					s_textFloat->setText( QString( "%1:%2" ).
						arg( m_clip->startPosition().getBar() + 1 ).
						arg( m_clip->startPosition().getTicks() %
								TimePos::ticksPerBar() ) );
				}
				else if( m_action == Action::Resize || m_action == Action::ResizeLeft )
				{
					s_textFloat->setTitle( tr( "Current length" ) );
					s_textFloat->setText( tr( "%1:%2 (%3:%4 to %5:%6)" ).
							arg( m_clip->length().getBar() ).
							arg( m_clip->length().getTicks() %
									TimePos::ticksPerBar() ).
							arg( m_clip->startPosition().getBar() + 1 ).
							arg( m_clip->startPosition().getTicks() %
									TimePos::ticksPerBar() ).
							arg( m_clip->endPosition().getBar() + 1 ).
							arg( m_clip->endPosition().getTicks() %
									TimePos::ticksPerBar() ) );
				}
				// s_textFloat->reparent( this );
				// setup text-float as if Clip was already moved/resized
				s_textFloat->moveGlobal( this, QPoint( width() + 2, height() + 2) );
				if ( m_action != Action::Split) { s_textFloat->show(); }
			}

			delete m_hint;
			QString hint;
			if (m_action == Action::Move || m_action == Action::MoveSelection)
			{
				hint = tr("Press <%1> and drag to make a copy.");
			}
			else if (m_action == Action::Split)
			{
				hint = dynamic_cast<MidiClipView*>(this)
					? tr("Press <%1> or <Alt> for unquantized splitting.\nPress <Shift> for destructive splitting.")
					: tr("Press <%1> or <Alt> for unquantized splitting.");
			}
			else if ((dynamic_cast<MidiClip*>(m_clip) || dynamic_cast<AutomationClip*>(m_clip)) && !fixedClips())
			{
				hint = tr("Press <%1> or <Alt> for unquantized resizing.") + "\n"
					+ tr("<Shift> am rechten Rand: Clip virtuell wiederholen (Loop)");
			}
			else
			{
				hint = tr("Press <%1> or <Alt> for unquantized resizing.");
			}
			m_hint = TextFloat::displayMessage( tr( "Hint" ), hint.arg(UI_COPY_KEY),
					embed::getIconPixmap( "hint" ), 0 );
		}
	}
	else if( me->button() == Qt::RightButton )
	{
		if( me->modifiers() & Qt::ControlModifier )
		{
			toggleMute( active );
		}
		else if( me->modifiers() & Qt::ShiftModifier && !fixedClips() )
		{
			remove( active );
		}
		if (m_action == Action::Split)
		{
			m_action = Action::None;
			setMarkerEnabled(false);
			update();
		}
	}
	else if( me->button() == Qt::MiddleButton )
	{
		if( me->modifiers() & Qt::ControlModifier )
		{
			toggleMute( active );
		}
		else if( !fixedClips() )
		{
			remove( active );
		}
	}
}




void ClipView::mouseMoveEvent( QMouseEvent * me )
{
	if( m_action == Action::CopySelection || m_action == Action::ToggleSelected )
	{
		if( mouseMovedDistance( me, 2 ) == true )
		{
			QVector<ClipView *> clipViews;
			if( m_action == Action::CopySelection )
			{
				// Collect all selected Clips
				QVector<selectableObject *> so =
					m_trackView->trackContainerView()->selectedObjects();
				for (const auto& selectedClip : so)
				{
					auto clipv = dynamic_cast<ClipView*>(selectedClip);
					if( clipv != nullptr )
					{
						clipViews.push_back( clipv );
					}
				}
			}
			else
			{
				getGUI()->songEditor()->m_editor->selectAllClips( false );
				clipViews.push_back( this );
			}
			// Clear the action here because mouseReleaseEvent will not get
			// triggered once we go into drag.
			m_action = Action::None;

			// Custom: Ctrl+Shift+drag creates linked copies (they share their content)
			const bool linked = me->modifiers() & Qt::ShiftModifier;
			if (linked)
			{
				for (const auto clipView : clipViews)
				{
					if (!clipView->m_clip->isLinked())
					{
						clipView->m_clip->setLinkId(QUuid::createUuid().toString(QUuid::WithoutBraces));
					}
				}
			}

			// Write the Clips to the DataFile for copying
			DataFile dataFile = createClipDataFiles( clipViews );
			if (linked) { dataFile.content().firstChildElement("copyMetadata").setAttribute("linked", 1); }

			// TODO -- thumbnail for all selected
			QPixmap thumbnail = grab().scaled(
				128, 128,
				Qt::KeepAspectRatio,
				Qt::SmoothTransformation );
			new StringPairDrag( QString( "clip_%1" ).arg(
								static_cast<int>(m_clip->getTrack()->type()) ),
								dataFile.toString(), thumbnail, this );
		}
	}

	if (me->modifiers() & KBD_COPY_MODIFIER)
	{
		delete m_hint;
		m_hint = nullptr;
	}

	const auto pos = position(me);
	const float ppb = m_trackView->trackContainerView()->pixelsPerBar();
	if ((m_action == Action::Move || m_action == Action::MoveSelection) && !fixedClips())
	{
		const QPoint global = QCursor::pos();
		TrackDraftsPanel::updateDropHint(&global);
	}
	if( m_action == Action::Move )
	{
		TimePos newPos = draggedClipPos( me );
		m_clip->movePosition(newPos);
		newPos = m_clip->startPosition(); // Get the real position the Clip was dragged to for the label
		m_trackView->getTrackContentWidget()->changePosition();
		moveCompanions(); // Custom
		s_textFloat->setText( QString( "%1:%2" ).
				arg( newPos.getBar() + 1 ).
				arg( newPos.getTicks() %
						TimePos::ticksPerBar() ) );
		s_textFloat->moveGlobal( this, QPoint( width() + 2, height() + 2 ) );
	}
	else if( m_action == Action::MoveSelection )
	{
		// 1: Find the position we want to move the grabbed Clip to
		TimePos newPos = draggedClipPos( me );

		// 2: Handle moving the other selected Clips the same distance
		QVector<selectableObject *> so =
			m_trackView->trackContainerView()->selectedObjects();
		QVector<Clip *> clips; // List of selected clips
		int leftmost = 0; // Leftmost clip's offset from grabbed clip
		// Populate clips, find leftmost
		for( QVector<selectableObject *>::iterator it = so.begin();
							it != so.end(); ++it )
		{
			auto clipv = dynamic_cast<ClipView*>(*it);
			if( clipv == nullptr ) { continue; }
			clips.push_back( clipv->m_clip );
			int index = std::distance( so.begin(), it );
			leftmost = std::min(leftmost, m_initialOffsets[index].getTicks());
		}
		// Make sure the leftmost clip doesn't get moved to a negative position
		if ( newPos.getTicks() + leftmost < 0 ) { newPos = -leftmost; }

		for( QVector<Clip *>::iterator it = clips.begin();
							it != clips.end(); ++it )
		{
			int index = std::distance( clips.begin(), it );
			( *it )->movePosition( newPos + m_initialOffsets[index] );
		}
		moveCompanions(); // Custom
	}
	else if( m_action == Action::Resize || m_action == Action::ResizeLeft )
	{
		const float snapSize = getGUI()->songEditor()->m_editor->getSnapSize();
		// Length in ticks of one snap increment
		const TimePos snapLength = TimePos( (int)(snapSize * TimePos::ticksPerBar()) );

		if( m_action == Action::Resize )
		{
			// The clip's new length
			TimePos l = static_cast<int>(pos.x() * TimePos::ticksPerBar() / ppb);

			auto midiClip = dynamic_cast<MidiClip*>(m_clip);
			auto autoClip = dynamic_cast<AutomationClip*>(m_clip);
			// Custom: Shift-drag on the right edge of a MIDI/automation clip repeats it virtually (loop)
			if ((midiClip || autoClip) && !fixedClips() && (me->modifiers() & Qt::ShiftModifier) && !unquantizedModHeld(me))
			{
				const auto loopLength = [&] { return midiClip ? midiClip->loopLength() : autoClip->loopLength(); };
				const int offset = m_clip->startTimeOffset();
				const TimePos newLength = TimePos(l).quantize(snapSize);
				if (m_resizeGroup.empty()) { setupResizeGroup(false); }
				// every clip of the group is extended by the same amount and loops its own original part
				applyGroupResize(newLength - m_resizeGroup.front().initialLength, true);
				tick_t original = loopLength();
				if (original <= 0) { original = std::max<tick_t>(1, m_clip->length() - offset); }

				s_textFloat->setTitle(loopLength() > 0
					? tr("Loop: %1x").arg(QString::number((m_clip->length() - offset) / static_cast<double>(original), 'f', 2))
					: tr("Loop: aus"));
			}
			// If the user is holding alt, or pressed ctrl after beginning the drag, don't quantize
			else if ( unquantizedModHeld(me) )
			{	// We want to preserve this adjusted offset,
				// even if the user switches to snapping later
				setInitialPos( m_initialMousePos );
				// Don't resize to less than 1 tick
				m_clip->changeLength( qMax<int>( 1, l ) );
				m_clip->setAutoResize(false);
			}
			else if ( me->modifiers() & Qt::ShiftModifier )
			{	// If shift is held, quantize clip's end position
				TimePos end = TimePos( m_initialClipPos + l ).quantize( snapSize );
				// The end position has to be after the clip's start
				TimePos min = m_initialClipPos.quantize( snapSize );
				if ( min <= m_initialClipPos ) min += snapLength;

				int newLength = qMax<int>(min - m_initialClipPos, end - m_initialClipPos);
				if (newLength != m_clip->length())
				{
					m_clip->changeLength(newLength);
					m_clip->setAutoResize(false);
				}
			}
			else
			{	// Otherwise, resize in fixed increments
				TimePos initialLength = m_initialClipEnd - m_initialClipPos;
				TimePos offset = TimePos( l - initialLength ).quantize( snapSize );
				// Don't resize to less than 1 tick
				auto min = TimePos(initialLength % snapLength);
				if (min < 1) min += snapLength;

				int newLength = qMax<int>(min, initialLength + offset);
				if (newLength != m_clip->length())
				{
					m_clip->changeLength(newLength);
					m_clip->setAutoResize(false);
				}
			}
			// Custom: the other selected clips follow by the same amount
			if (m_resizeGroup.size() > 1 && !((midiClip || autoClip) && !fixedClips()
				&& (me->modifiers() & Qt::ShiftModifier) && !unquantizedModHeld(me)))
			{
				applyGroupResize(m_clip->length() - m_resizeGroup.front().initialLength, false);
			}
			if (!((midiClip || autoClip) && !fixedClips() && (me->modifiers() & Qt::ShiftModifier) && !unquantizedModHeld(me)))
			{
				shrinkGroupLoops();
			}
		}
		else
		{
			auto pClip = dynamic_cast<PatternClip*>(m_clip);

			const int x = mapToParent(pos).x() - m_initialMousePos.x();

			TimePos t = qMax( 0, (int)
								m_trackView->trackContainerView()->currentPosition() +
								static_cast<int>( x * TimePos::ticksPerBar() / ppb ) );

			if (!isResizableBeforeStart())
			{
				t = std::max(t, static_cast<TimePos>(m_clip->startPosition() + m_clip->startTimeOffset()));
			}

			if( unquantizedModHeld(me) )
			{	// We want to preserve this adjusted offset,
				// even if the user switches to snapping later
				setInitialPos( m_initialMousePos );
				//Don't resize to less than 1 tick
				t = qMin<int>( m_initialClipEnd - 1, t);
			}
			else if( me->modifiers() & Qt::ShiftModifier )
			{	// If shift is held, quantize clip's start position
				// Don't let the start position move past the end position
				TimePos max = m_initialClipEnd.quantize( snapSize );
				if ( max >= m_initialClipEnd ) max -= snapLength;
				t = qMin<int>( max, t.quantize( snapSize ) );
			}
			else
			{	// Otherwise, resize in fixed increments
				// Don't resize to less than 1 tick
				TimePos initialLength = m_initialClipEnd - m_initialClipPos;
				auto minLength = TimePos(initialLength % snapLength);
				if (minLength < 1) minLength += snapLength;
				TimePos offset = TimePos(t - m_initialClipPos).quantize( snapSize );
				t = qMin<int>( m_initialClipEnd - minLength, m_initialClipPos + offset );
			}

			TimePos positionOffset = m_clip->startPosition() - t;
			int newLength = m_clip->length() + positionOffset;
			if (newLength >= 1 && positionOffset != 0)
			{
				m_clip->movePosition(t);
				m_clip->changeLength(newLength);
				if (pClip)
				{
					// Modulus the start time offset as we need it only for offsets
					// inside the pattern length. This is done to prevent a value overflow.
					// The start time offset may still become larger than the pattern length
					// whenever the pattern length decreases without a clip resize following.
					// To deal safely with it, always modulus before use.
					tick_t patternLength = Engine::patternStore()->lengthOfPattern(pClip->patternIndex())
							* TimePos::ticksPerBar();
					TimePos position = (pClip->startTimeOffset() + positionOffset) % patternLength;
					pClip->setStartTimeOffset(position);
				}
				else
				{
					m_clip->setStartTimeOffset(m_clip->startTimeOffset() + positionOffset);
				}
				m_clip->setAutoResize(false);
			}
		}
		s_textFloat->setText( tr( "%1:%2 (%3:%4 to %5:%6)" ).
				arg( m_clip->length().getBar() ).
				arg( m_clip->length().getTicks() %
						TimePos::ticksPerBar() ).
				arg( m_clip->startPosition().getBar() + 1 ).
				arg( m_clip->startPosition().getTicks() %
						TimePos::ticksPerBar() ).
				arg( m_clip->endPosition().getBar() + 1 ).
				arg( m_clip->endPosition().getTicks() %
						TimePos::ticksPerBar() ) );
		s_textFloat->moveGlobal( this, QPoint( width() + 2, height() + 2) );
	}
	else if( m_action == Action::Split )
	{
		setCursor(Qt::SplitHCursor);
		setMarkerPos(knifeMarkerPos(me));
		update();
	}
	// None of the actions above, we will just handle the cursor
	else { updateCursor(me); }
}




void ClipView::setupResizeGroup(bool wholeSelection)
{
	m_resizeGroup.clear();
	std::vector<ClipView*> views;
	if (wholeSelection)
	{
		for (const auto object : m_trackView->trackContainerView()->selectedObjects())
		{
			auto clipView = dynamic_cast<ClipView*>(object);
			if (clipView && clipView != this && clipView->m_clip->manuallyResizable() && !clipView->fixedClips())
			{
				views.push_back(clipView);
			}
		}
	}
	views.insert(views.begin(), this);
	for (const auto view : views)
	{
		Clip* clip = view->m_clip;
		if (view != this || wholeSelection) { clip->addJournalCheckPoint(); }
		tick_t loopOriginal = 0;
		bool looped = false;
		if (auto midiClip = dynamic_cast<MidiClip*>(clip))
		{
			looped = midiClip->isLooped();
			loopOriginal = looped ? midiClip->loopLength() : clip->length() - clip->startTimeOffset();
		}
		else if (auto autoClip = dynamic_cast<AutomationClip*>(clip))
		{
			looped = autoClip->isLooped();
			loopOriginal = looped ? autoClip->loopLength() : clip->length() - clip->startTimeOffset();
		}
		const auto midiClip = dynamic_cast<MidiClip*>(clip);
		m_resizeGroup.push_back({clip, clip->length(), std::max<tick_t>(0, loopOriginal), looped,
			midiClip != nullptr && midiClip->hasNotesBeyondLoop()});
	}
}




//! Custom: a normal (non-Shift) resize that cuts into the original part of a loop shortens the loop to what
//! stays visible, so a later Shift-drag repeats the shorter part. Dragging back out restores the original loop.
void ClipView::shrinkGroupLoops()
{
	for (const auto& entry : m_resizeGroup)
	{
		if (!entry.looped || entry.loopOriginal <= 0) { continue; }
		Clip* clip = entry.clip;
		const tick_t visible = std::max<tick_t>(1, clip->length() - clip->startTimeOffset());
		const tick_t loopLength = std::min<tick_t>(entry.loopOriginal, visible);
		if (auto midiClip = dynamic_cast<MidiClip*>(clip)) { midiClip->setLoopLength(loopLength); }
		else if (auto autoClip = dynamic_cast<AutomationClip*>(clip)) { autoClip->setLoopLength(loopLength); }
	}
}




void ClipView::applyGroupResize(tick_t delta, bool loop)
{
	for (const auto& entry : m_resizeGroup)
	{
		Clip* clip = entry.clip;
		if (!loop && clip == m_clip) { continue; } // already resized by the normal code
		TimePos target = std::max<tick_t>(1, entry.initialLength + delta);
		if (loop && entry.loopOriginal > 0)
		{
			// Custom: re-dragging a loop with notes behind its end (they do not grow it automatically) takes them in
			tick_t loopOriginal = entry.loopOriginal;
			if (const auto midiClip = dynamic_cast<MidiClip*>(clip); midiClip && entry.looped && entry.notesBeyondLoop)
			{
				loopOriginal = std::max<tick_t>(loopOriginal, midiClip->loopLengthForNotes());
			}
			const TimePos originalClipLength = loopOriginal + clip->startTimeOffset();
			tick_t loopLength = loopOriginal;
			if (target <= originalClipLength)
			{
				// dragged back onto the original: remove the loop
				loopLength = 0;
				target = originalClipLength;
			}
			if (auto midiClip = dynamic_cast<MidiClip*>(clip)) { midiClip->setLoopLength(loopLength); }
			else if (auto autoClip = dynamic_cast<AutomationClip*>(clip)) { autoClip->setLoopLength(loopLength); }
		}
		if (target != clip->length()) { clip->changeLength(target); }
		clip->setAutoResize(false);
	}
}




void ClipView::mouseReleaseEvent( QMouseEvent * me )
{
	// Custom: clips dropped on the drafts folder (tab or open panel) of a track go into its drafts
	if ((m_action == Action::Move || m_action == Action::MoveSelection) && !fixedClips())
	{
		TrackDraftsPanel::updateDropHint(nullptr);
		if (auto panel = TrackDraftsPanel::panelAt(QCursor::pos()))
		{
			QVector<ClipView*> moved;
			if (m_action == Action::MoveSelection)
			{
				for (const auto object : m_trackView->trackContainerView()->selectedObjects())
				{
					if (auto clipView = dynamic_cast<ClipView*>(object)) { moved.push_back(clipView); }
				}
			}
			if (moved.isEmpty()) { moved.push_back(this); }
			m_action = Action::None;
			s_textFloat->hide();
			setCursor(Qt::ArrowCursor);
			restoreCompanions(); // the automation stays where it was
			m_moveCompanions.clear();
			panel->absorbClips(moved);
			return;
		}
	}

	m_moveCompanions.clear(); // Custom

	// If the Action::CopySelection was chosen as the action due to mouse movement,
	// it will have been cleared.  At this point Toggle is the desired action.
	// An active StringPairDrag will prevent this method from being called,
	// so a real Action::CopySelection would not have occurred.
	if( m_action == Action::CopySelection ||
	    ( m_action == Action::ToggleSelected && mouseMovedDistance( me, 2 ) == false ) )
	{
		setSelected( !isSelected() );
	}
	else if( m_action == Action::Move || m_action == Action::Resize || m_action == Action::ResizeLeft )
	{
		// Custom: a MIDI/automation clip extended to the left gets real empty space at its start,
		// so the piano roll / automation editor show the gap before the content
		const int offset = m_clip->startTimeOffset();
		if (m_action == Action::ResizeLeft && offset > 0)
		{
			if (m_clip->isLinked()) {} // linked: the content is shared, only this clip's offset changes
			else if (auto midiClip = dynamic_cast<MidiClip*>(m_clip); midiClip && !midiClip->isLooped())
			{
				midiClip->shiftContent(offset);
				midiClip->setStartTimeOffset(0);
			}
			else if (auto autoClip = dynamic_cast<AutomationClip*>(m_clip); autoClip && !autoClip->isLooped())
			{
				autoClip->shiftContent(offset);
				autoClip->setStartTimeOffset(0);
			}
		}
		// Custom: a loop shortened without Shift drops the content behind its new end,
		// so the shorter part stays the repeating unit (not for linked clips: their content is shared)
		if (m_action == Action::Resize)
		{
			for (const auto& entry : m_resizeGroup)
			{
				if (!entry.looped || entry.clip->isLinked()) { continue; }
				if (auto midiClip = dynamic_cast<MidiClip*>(entry.clip);
					midiClip && midiClip->isLooped() && midiClip->loopLength() < entry.loopOriginal)
				{
					midiClip->trimToLoop();
				}
				else if (auto autoClip = dynamic_cast<AutomationClip*>(entry.clip);
					autoClip && autoClip->isLooped() && autoClip->loopLength() < entry.loopOriginal)
				{
					autoClip->trimToLoop();
				}
			}
		}
		// TODO: Fix m_clip->setJournalling() consistency
		m_clip->setJournalling( true );
		m_resizeGroup.clear();
	}
	else if( m_action == Action::Split )
	{
		const float ppb = m_trackView->trackContainerView()->pixelsPerBar();
		const TimePos relPos = position(me).x() * TimePos::ticksPerBar() / ppb;
		if (me->modifiers() & Qt::ShiftModifier)
		{
			destructiveSplitClip(unquantizedModHeld(me) ? relPos : quantizeSplitPos(relPos));
		}
		else
		{
			splitClip(unquantizedModHeld(me) ? relPos : quantizeSplitPos(relPos));
		}
		setMarkerEnabled(false);
	}

	m_action = Action::None;
	delete m_hint;
	m_hint = nullptr;
	s_textFloat->hide();
	updateCursor(me);
	selectableObject::mouseReleaseEvent( me );
}




void ClipView::contextMenuEvent( QContextMenuEvent * cme )
{
	QVector<ClipView*> selectedClips = getClickedClips();

	// Depending on whether we right-clicked a selection or an individual Clip we will have
	// different labels for the actions.
	bool individualClip = selectedClips.size() <= 1;

	if( cme->modifiers() )
	{
		return;
	}

	QMenu contextMenu( this );

	if( fixedClips() == false )
	{
		contextMenu.addAction(
			embed::getIconPixmap( "cancel" ),
			individualClip
				? tr("Delete (middle mousebutton)")
				: tr("Delete selection (middle mousebutton)"),
			[this](){ contextMenuAction( ContextMenuAction::Remove ); } );

		contextMenu.addSeparator();

		contextMenu.addAction(
			embed::getIconPixmap( "edit_cut" ),
			individualClip
				? tr("Cut")
				: tr("Cut selection"),
			[this](){ contextMenuAction( ContextMenuAction::Cut ); } );
	}

	contextMenu.addAction(
		embed::getIconPixmap( "edit_copy" ),
		individualClip
			? tr("Copy")
			: tr("Copy selection"),
		[this](){ contextMenuAction( ContextMenuAction::Copy ); } );

	auto pasteAction = contextMenu.addAction(
		embed::getIconPixmap("edit_paste"),
		tr("Paste"),
		[this](){ contextMenuAction(ContextMenuAction::Paste); }
	);

	pasteAction->setEnabled(
		Clipboard::hasFormat(Clipboard::MimeType::StringPair) && getTrackView()->getTrackContentWidget()
			->canPasteSelection(m_clip->startPosition(), Clipboard::getMimeData())
	);

	contextMenu.addSeparator();

	contextMenu.addAction(
		embed::getIconPixmap( "muted" ),
		(individualClip
			? tr("Mute/unmute (<%1> + middle click)")
			: tr("Mute/unmute selection (<%1> + middle click)")).arg(UI_CTRL_KEY),
		[this](){ contextMenuAction( ContextMenuAction::Mute ); } );

	contextMenu.addSeparator();

	QMenu colorMenu (tr("Clip color"), this);
	colorMenu.setIcon(embed::getIconPixmap("colorize"));
	colorMenu.addAction(tr("Change"), this, SLOT(selectColor()));
	colorMenu.addAction(tr("Reset"), this, SLOT(resetColor()));
	colorMenu.addAction(tr("Pick random"), this, SLOT(randomizeColor()));
	contextMenu.addMenu(&colorMenu);

	contextMenu.addAction(
		m_clip->getAutoResize() ? embed::getIconPixmap("auto_resize_disable") : embed::getIconPixmap("auto_resize"),
		m_clip->getAutoResize() ? tr("Disable auto-resize") : tr("Enable auto-resize"),
		this, &ClipView::toggleSelectedAutoResize
	);

	// Custom: drafts folder of the track
	if (!fixedClips() && m_trackView->getTrackContentWidget()->draftsPanel() != nullptr)
	{
		contextMenu.addSeparator();
		contextMenu.addAction(individualClip ? tr("Als Entwurf speichern") : tr("Auswahl als Entw\xc3\xbc" "rfe speichern"),
			this, [selectedClips] {
				QVector<ClipView*> movable;
				for (const auto clipView : selectedClips)
				{
					if (clipView->getTrackView()->getTrackContentWidget()->draftsPanel() != nullptr)
					{
						movable.push_back(clipView);
					}
				}
				moveToDrafts(movable);
			});
	}

	// Custom: bounce a clip to audio (with its tail) onto a sample track below
	if (!fixedClips() && m_clip->getTrack()->trackContainer() == Engine::getSong()
		&& (m_clip->getTrack()->type() == Track::Type::Instrument || m_clip->getTrack()->type() == Track::Type::Sample))
	{
		contextMenu.addAction(embed::getIconPixmap("bounce", 16, 16),
			individualClip ? tr("Bounce (Block zu Audio)") : tr("Bounce (jeden Block zu Audio)"),
			this, [selectedClips] {
				std::vector<QPointer<Clip>> clips;
				for (const auto clipView : selectedClips)
				{
					const auto type = clipView->getClip()->getTrack()->type();
					if (type == Track::Type::Instrument || type == Track::Type::Sample) { clips.emplace_back(clipView->getClip()); }
				}
				// all bounces are one undo step (the renders run their own event loops)
				ProjectJournal::Group journalGroup;
				for (const auto& clip : clips)
				{
					if (clip) { getGUI()->mainWindow()->bounceClip(clip); }
				}
			});
	}

	// Custom: linked clips
	if (!fixedClips() && m_clip->linkGroupSize() >= 2)
	{
		contextMenu.addSeparator();
		contextMenu.addAction(tr("Verkn\xc3\xbcpfte Bl\xc3\xb6" "cke ausw\xc3\xa4hlen (%1)").arg(m_clip->linkGroupSize()),
			this, [this] { selectLinkedClips(); });
		contextMenu.addAction(individualClip ? tr("Verkn\xc3\xbcpfung l\xc3\xb6sen") : tr("Verkn\xc3\xbcpfung der Auswahl l\xc3\xb6sen"),
			this, [selectedClips] {
				for (const auto clipView : selectedClips)
				{
					clipView->getClip()->getTrack()->addJournalCheckPoint();
					clipView->getClip()->setLinkId(QString());
				}
				Engine::getSong()->setModified();
				Engine::getSong()->syncLinkedClips();
			});
	}

	constructContextMenu( &contextMenu );

	contextMenu.exec( QCursor::pos() );
}

void ClipView::selectLinkedClips()
{
	const QString id = m_clip->linkId();
	if (id.isEmpty()) { return; }
	for (const auto object : m_trackView->trackContainerView()->selectedObjects()) { object->setSelected(false); }
	for (const auto trackView : m_trackView->trackContainerView()->trackViews())
	{
		for (const auto clipView : trackView->getTrackContentWidget()->clipViews())
		{
			if (clipView->getClip()->linkId() == id) { clipView->setSelected(true); }
		}
	}
}


// This method processes the actions from the context menu of the Clip View.
void ClipView::contextMenuAction( ContextMenuAction action )
{
	QVector<ClipView *> active = getClickedClips();
	// active will be later used for the remove, copy, cut or toggleMute methods

	switch( action )
	{
		case ContextMenuAction::Remove:
			remove( active );
			break;
		case ContextMenuAction::Cut:
			cut( active );
			break;
		case ContextMenuAction::Copy:
			copy( active );
			break;
		case ContextMenuAction::Paste:
			paste();
			break;
		case ContextMenuAction::Mute:
			toggleMute( active );
			break;
	}
}

QVector<ClipView *> ClipView::getClickedClips()
{
	// Get a list of selected selectableObjects
	QVector<selectableObject *> sos = getGUI()->songEditor()->m_editor->selectedObjects();

	// Convert to a list of selected ClipVs
	QVector<ClipView *> selection;
	selection.reserve( sos.size() );
	for( auto so: sos )
	{
		auto clipv = dynamic_cast<ClipView*>(so);
		if( clipv != nullptr )
		{
			selection.append( clipv );
		}
	}

	// If we clicked part of the selection, affect all selected clips. Otherwise affect the clip we clicked
	return selection.contains(this)
		? selection
		: QVector<ClipView *>( 1, this );
}

void ClipView::removeWithoutJournal()
{
	close();
	if (m_clip->getTrack())
	{
		auto guard = Engine::audioEngine()->requestChangesGuard();
		m_clip->getTrack()->removeClip(m_clip);
	}
	m_clip->deleteLater();
	m_trackView->update();
}


void ClipView::moveToDrafts(const QVector<ClipView*>& clipViews)
{
	// every clip goes into the drafts folder of its own track
	QVector<Track*> tracks;
	for (const auto clipView : clipViews)
	{
		auto track = clipView->getClip()->getTrack();
		if (!tracks.contains(track)) { tracks.push_back(track); }
	}
	for (const auto track : tracks) { track->addJournalCheckPoint(); }
	for (const auto clipView : clipViews)
	{
		clipView->getClip()->getTrack()->addDraft(clipView->getClip());
		clipView->removeWithoutJournal();
	}
	Engine::getSong()->setModified();
	Engine::getSong()->updateLength();
}


void ClipView::remove( QVector<ClipView *> clipvs )
{
	for( auto clipv: clipvs )
	{
		// No need to check if it's nullptr because we check when building the QVector
		clipv->remove();
	}
}

void ClipView::copy( QVector<ClipView *> clipvs )
{
	// For copyStringPair()
	using namespace Clipboard;

	// Write the Clips to a DataFile for copying
	DataFile dataFile = createClipDataFiles( clipvs );

	// Copy the Clip type as a key and the Clip data file to the clipboard
	copyStringPair( QString( "clip_%1" ).arg( static_cast<int>(m_clip->getTrack()->type()) ),
		dataFile.toString() );
}

void ClipView::cut( QVector<ClipView *> clipvs )
{
	// Copy the selected Clips
	copy( clipvs );

	// Now that the Clips are copied we can delete them, since we are cutting
	remove( clipvs );
}

void ClipView::paste()
{
	// For getMimeData()
	using namespace Clipboard;

	// If possible, paste the selection on the TimePos of the selected Track and remove it
	TimePos clipPos{m_clip->startPosition()};

	TrackContentWidget *tcw = getTrackView()->getTrackContentWidget();

	if( tcw->pasteSelection( clipPos, getMimeData() ) )
	{
		// If we succeed on the paste we delete the Clip we pasted on
		remove();
	}
}

void ClipView::toggleMute( QVector<ClipView *> clipvs )
{
	for( auto clipv: clipvs )
	{
		// No need to check for nullptr because we check while building the clipvs QVector
		clipv->getClip()->toggleMute();
	}
}

void ClipView::toggleSelectedAutoResize()
{
	const bool newState = !m_clip->getAutoResize();
	std::set<Track*> journaledTracks;
	for (auto clipv: getClickedClips())
	{
		Clip* clip = clipv->getClip();
		if (journaledTracks.insert(clip->getTrack()).second) { clip->getTrack()->addJournalCheckPoint(); }
		clip->setAutoResize(newState);
		clip->updateLength();
	}
}

float ClipView::pixelsPerBar() const
{
	return m_trackView->trackContainerView()->pixelsPerBar();
}


void ClipView::collectMoveCompanions(const QVector<ClipView*>& moved)
{
	m_moveCompanions.clear();
	m_companionsJournalled = false;
	m_moveAnchorStart = m_clip->startPosition();
	if (fixedClips()) { return; }

	std::set<const Clip*> movedClips;
	for (const auto clipView : moved) { movedClips.insert(clipView->m_clip); }
	std::set<const Clip*> added;
	for (const auto clipView : moved)
	{
		Track* ownerTrack = clipView->m_trackView->getTrack();
		if (ownerTrack->type() != Track::Type::Instrument) { continue; }
		const TimePos begin = clipView->m_clip->startPosition();
		const TimePos end = clipView->m_clip->endPosition();
		for (Track* child : ownerTrack->childTracks())
		{
			if (child->type() != Track::Type::Automation) { continue; }
			for (Clip* autoClip : child->getClips())
			{
				if (movedClips.count(autoClip) || added.count(autoClip)) { continue; }
				// below the instrument clip: overlapping it
				if (autoClip->startPosition() >= end || autoClip->endPosition() <= begin) { continue; }
				added.insert(autoClip);
				m_moveCompanions.push_back({autoClip, autoClip->startPosition()});
			}
		}
	}
	// journal now: same event loop pass as the moved clip's checkpoint -> one undo step for both
	for (const auto& companion : m_moveCompanions) { companion.clip->addJournalCheckPoint(); }
	m_companionsJournalled = true;
}


void ClipView::moveCompanions()
{
	if (m_moveCompanions.empty()) { return; }
	const tick_t delta = m_clip->startPosition() - m_moveAnchorStart;
	if (delta == 0 && !m_companionsJournalled) { return; }
	if (!m_companionsJournalled)
	{
		for (const auto& companion : m_moveCompanions)
		{
			if (companion.clip) { companion.clip->addJournalCheckPoint(); }
		}
		m_companionsJournalled = true;
	}
	for (const auto& companion : m_moveCompanions)
	{
		if (companion.clip)
		{
			companion.clip->movePosition(TimePos(std::max<tick_t>(0, companion.start + delta)));
		}
	}
}


void ClipView::restoreCompanions()
{
	for (const auto& companion : m_moveCompanions)
	{
		if (companion.clip) { companion.clip->movePosition(companion.start); }
	}
}


void ClipView::setInitialOffsets()
{
	QVector<selectableObject *> so = m_trackView->trackContainerView()->selectedObjects();
	QVector<TimePos> offsets;
	for (const auto& selectedClip : so)
	{
		auto clipv = dynamic_cast<ClipView*>(selectedClip);
		if( clipv == nullptr )
		{
			continue;
		}
		offsets.push_back( clipv->m_clip->startPosition() - m_initialClipPos );
	}

	m_initialOffsets = offsets;
}




bool ClipView::mouseMovedDistance( QMouseEvent * me, int distance )
{
	QPoint dPos = mapToGlobal(position(me)) - m_initialMouseGlobalPos;
	const int pixelsMoved = dPos.manhattanLength();
	return ( pixelsMoved > distance || pixelsMoved < -distance );
}




bool ClipView::unquantizedModHeld( QMouseEvent * me )
{
	return me->modifiers() & Qt::ControlModifier || me->modifiers() & Qt::AltModifier;
}




TimePos ClipView::draggedClipPos( QMouseEvent * me )
{
	//Pixels per bar
	const float ppb = m_trackView->trackContainerView()->pixelsPerBar();
	// The pixel distance that the mouse has moved
	const int mouseOff = mapToGlobal(position(me)).x() - m_initialMouseGlobalPos.x();
	TimePos newPos = m_initialClipPos + mouseOff * TimePos::ticksPerBar() / ppb;
	TimePos offset = newPos - m_initialClipPos;
	// If the user is holding alt, or pressed ctrl after beginning the drag, don't quantize
	if ( me->button() != Qt::NoButton || unquantizedModHeld(me) )
	{	// We want to preserve this adjusted offset,  even if the user switches to snapping
		setInitialPos( m_initialMousePos );
	}
	else if ( me->modifiers() & Qt::ShiftModifier )
	{	// If shift is held, quantize position (Default in 1.2.0 and earlier)
		// or end position, whichever is closest to the actual position
		TimePos startQ = newPos.quantize( getGUI()->songEditor()->m_editor->getSnapSize() );
		// Find start position that gives snapped clip end position
		TimePos endQ = ( newPos + m_clip->length() );
		endQ = endQ.quantize( getGUI()->songEditor()->m_editor->getSnapSize() );
		endQ = endQ - m_clip->length();

		// Select the position closest to actual position
		if (std::abs(newPos - startQ) < std::abs(newPos - endQ)) { newPos = startQ; }
		else newPos = endQ;
	}
	else
	{	// Otherwise, quantize moved distance (preserves user offsets)
		newPos = m_initialClipPos + offset.quantize( getGUI()->songEditor()->m_editor->getSnapSize() );
	}
	return newPos;
}


int ClipView::knifeMarkerPos( QMouseEvent * me )
{
	//Position relative to start of clip
	const int markerPos = position(me).x();

	//In unquantized mode, we don't have to mess with the position at all
	if ( unquantizedModHeld(me) ) { return markerPos; }
	else
	{	//Otherwise we...
		//1: Convert the position to a TimePos
		const float ppb = m_trackView->trackContainerView()->pixelsPerBar();
		TimePos midiPos = markerPos * TimePos::ticksPerBar() / ppb;
		//2: Snap to the correct position, based on modifier keys
		midiPos = quantizeSplitPos(midiPos);
		//3: Convert back to a pixel position
		return midiPos * ppb / TimePos::ticksPerBar();
	}
}




TimePos ClipView::quantizeSplitPos(TimePos midiPos)
{
	const float snapSize = getGUI()->songEditor()->m_editor->getSnapSize();
	// quantize the length of the new left clip...
	const TimePos leftPos = midiPos.quantize(snapSize);
	//...or right clip...
	const TimePos rightOff = m_clip->length() - midiPos;
	const TimePos rightPos = m_clip->length() - rightOff.quantize(snapSize);
	//...or the global gridlines
	const TimePos globalPos = TimePos(midiPos + m_initialClipPos).quantize(snapSize) - m_initialClipPos;
	//...whichever gives a position closer to the cursor
	if (abs(leftPos - midiPos) <= abs(rightPos - midiPos) && abs(leftPos - midiPos) <= abs(globalPos - midiPos)) { return leftPos; }
	else if (abs(rightPos - midiPos) <= abs(leftPos - midiPos) && abs(rightPos - midiPos) <= abs(globalPos - midiPos)) { return rightPos; }
	else { return globalPos; }
}




// Return the color that the Clip's background should be
QColor ClipView::getColorForDisplay( QColor defaultColor )
{
	// Get the pure Clip color
	// Custom: clips without own/track color take the color of their group
	auto clipColor = m_clip->color().value_or(m_clip->getTrack()->color().value_or(groupColor().value_or(defaultColor)));

	// Set variables
	QColor c, mutedCustomColor;
	bool muted = m_clip->getTrack()->isMuted() || m_clip->isMuted();
	mutedCustomColor = clipColor;
	mutedCustomColor.setHsv( mutedCustomColor.hsvHue(), mutedCustomColor.hsvSaturation() / 4, mutedCustomColor.value() );

	// Change the pure color by state: selected, muted, colored, normal
	if( isSelected() )
	{
		c = hasCustomColor()
			? ( muted
				? mutedCustomColor.darker( 350 )
				: clipColor.darker( 150 ) )
			: selectedColor();
	}
	else
	{
		if( muted )
		{
			c = hasCustomColor()
				? mutedCustomColor.darker( 250 )
				: mutedBackgroundColor();
		}
		else
		{
			c = clipColor;
		}
	}

	// Return color to caller
	return c;
}

auto ClipView::hasCustomColor() const -> bool
{
	return m_clip->color().has_value() || m_clip->getTrack()->color().has_value() || groupColor().has_value();
}

bool ClipView::splitClip(const TimePos pos)
{
	const TimePos splitPos = m_initialClipPos + pos;

	// Don't split if we slid off the Clip or if we're on the clip's start/end
	// Cutting at exactly the start/end position would create a zero length
	// clip (bad), and a clip the same length as the original one (pointless).
	if (splitPos <= m_initialClipPos || splitPos >= m_initialClipEnd) { return false; }

	m_clip->getTrack()->addJournalCheckPoint();
	m_clip->getTrack()->saveJournallingState(false);

	auto rightClip = m_clip->clone();

	m_clip->changeLength(splitPos - m_initialClipPos);
	m_clip->setAutoResize(false);

	rightClip->movePosition(splitPos);
	rightClip->changeLength(m_initialClipEnd - splitPos);
	rightClip->setStartTimeOffset(m_clip->startTimeOffset() - m_clip->length());
	rightClip->setAutoResize(false);

	m_clip->getTrack()->restoreJournallingState();
	return true;
}

std::optional<QColor> ClipView::groupColor() const
{
	return groupColorOf(m_trackView->getTrack());
}

std::optional<QColor> ClipView::groupColorOf(const Track* track)
{
	// nearest group above the track (automation tracks may sit below an instrument inside a group)
	int guard = 0;
	for (auto parent = track ? track->parentTrack() : nullptr; parent != nullptr && guard < 8; parent = parent->parentTrack(), ++guard)
	{
		if (parent->type() == Track::Type::Group) { return parent->color(); }
	}
	return std::nullopt;
}

} // namespace lmms::gui
