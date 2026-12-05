/*
 * MidiClip.cpp - implementation of class MidiClip, which holds notes
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2005-2007 Danny McRae <khjklujn/at/yahoo.com>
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

#include "MidiClip.h"

#include <algorithm>
#include <QDomElement>

#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "MidiClipView.h"
#include "PatternStore.h"
#include "PianoRoll.h"



namespace lmms
{

MidiClip::MidiClip( InstrumentTrack * _instrument_track ) :
	Clip( _instrument_track ),
	m_instrumentTrack( _instrument_track ),
	m_clipType( Type::BeatClip ),
	m_steps( TimePos::stepsPerBar() )
{
	if (_instrument_track->trackContainer()	== Engine::patternStore())
	{
		resizeToFirstTrack();
	}
	init();
}




MidiClip::MidiClip( const MidiClip& other ) :
	Clip(other),
	m_instrumentTrack( other.m_instrumentTrack ),
	m_clipType( other.m_clipType ),
	m_steps( other.m_steps ),
	m_loopLength( other.m_loopLength )
{
	for (const auto& note : other.m_notes)
	{
		m_notes.push_back(note->clone());
	}
	// Custom: variants
	m_activeVariant = other.m_activeVariant;
	for (const auto& variant : other.m_variants)
	{
		NoteVector copy;
		for (const auto& note : variant) { copy.push_back(note->clone()); }
		m_variants.push_back(std::move(copy));
	}

	init();
}


MidiClip::~MidiClip()
{
	emit destroyedMidiClip( this );

	for (const auto& note : m_notes)
	{
		delete note;
	}

	m_notes.clear();

	for (auto& variant : m_variants) // Custom
	{
		for (const auto& note : variant) { delete note; }
	}
}




void MidiClip::resizeToFirstTrack()
{
	// Resize this track to be the same as existing tracks in the pattern
	const TrackContainer::TrackList & tracks =
		m_instrumentTrack->trackContainer()->tracks();
	for (const auto& track : tracks)
	{
		if (track->type() == Track::Type::Instrument)
		{
			if (track != m_instrumentTrack)
			{
				const auto& instrumentTrackClips = m_instrumentTrack->getClips();
				const auto currentClipIt = std::ranges::find(instrumentTrackClips, this);
				unsigned int currentClip = currentClipIt != instrumentTrackClips.end() ?
					std::distance(instrumentTrackClips.begin(), currentClipIt) : -1;
				m_steps = static_cast<MidiClip*>(track->getClip(currentClip))->m_steps;
			}
			break;
		}
	}
}




void MidiClip::init()
{
	connect(Engine::getSong(), &Song::timeSignatureChanged, this, &MidiClip::changeTimeSignature);
	if (getTrack()->trackContainer() != Engine::patternStore())
	{
		saveJournallingState(false);
		updateLength();
		restoreJournallingState();
	}
}




void MidiClip::setLoopLength(tick_t length)
{
	length = std::max<tick_t>(0, length);
	if (m_loopLength == length) { return; }
	m_loopLength = length;
	emit dataChanged();
}




void MidiClip::shiftContent(int delta)
{
	for (auto& note : m_notes) { note->setPos(std::max(0, note->pos() + delta)); }
	emit dataChanged();
}




void MidiClip::trimToLoop()
{
	if (!isLooped()) { return; }
	bool removed = false;
	instrumentTrack()->lock();
	for (auto it = m_notes.begin(); it != m_notes.end();)
	{
		if ((*it)->pos() >= m_loopLength) { delete *it; it = m_notes.erase(it); removed = true; }
		else { ++it; }
	}
	instrumentTrack()->unlock();
	if (!removed) { return; }
	checkType();
	emit dataChanged();
}




bool MidiClip::hasNotesBeyondLoop() const
{
	if (!isLooped()) { return false; }
	return std::any_of(m_notes.begin(), m_notes.end(),
		[this](const Note* note) { return note->length() > 0 && note->pos() >= m_loopLength; });
}




tick_t MidiClip::loopLengthForNotes() const
{
	tick_t maxEnd = 0;
	for (const auto& note : m_notes)
	{
		// notes reaching over the end just ring out, only their start counts
		if (note->length() > 0) { maxEnd = std::max<tick_t>(maxEnd, note->pos() + 1); }
	}
	return maxEnd > 0 ? TimePos(maxEnd).nextFullBar() * TimePos::ticksPerBar() : 0;
}




void MidiClip::fitLoopToNotes()
{
	if (!hasNotesBeyondLoop()) { return; }
	m_loopLength = std::max<tick_t>(m_loopLength, loopLengthForNotes());
	if (length() - startTimeOffset() < m_loopLength) { changeLength(m_loopLength + startTimeOffset()); }
	emit dataChanged();
}




TimePos MidiClip::noteRangeEnd() const
{
	return isLooped() ? TimePos(m_loopLength) : TimePos(length() - startTimeOffset());
}




void MidiClip::updateLength()
{
	// Custom: a looped clip keeps its total length and its loop. Notes added behind the loop end do not grow it
	// any longer (they stay silent until the loop is fitted: Piano Roll button or Shift-drag in the song editor)
	if (isLooped()) { return; }

	// If the clip hasn't already been manually resized, automatically resize it.
	if (getAutoResize())
	{
		if (m_instrumentTrack->trackContainer()->type() == TrackContainer::Type::Pattern)
		{
			changeLength(beatClipLength());
			updatePatternTrack();
			return;
		}
		tick_t max_length = TimePos::ticksPerBar();

		for (const auto& note : m_notes)
		{
			if (note->length() > 0)
			{
				max_length = std::max<tick_t>(max_length, note->endPos());
			}
		}
		changeLength( TimePos( max_length ).nextFullBar() *
							TimePos::ticksPerBar() );
		setStartTimeOffset(TimePos(0));
		updatePatternTrack();
	}
}




TimePos MidiClip::beatClipLength() const
{
	tick_t max_length = TimePos::ticksPerBar();

	for (const auto& note : m_notes)
	{
		if (note->type() == Note::Type::Step)
		{
			max_length = std::max<tick_t>(max_length, note->pos() + 1);
		}
	}

	if (m_steps != TimePos::stepsPerBar())
	{
		max_length = m_steps * TimePos::ticksPerBar() / TimePos::stepsPerBar();
	}

	return TimePos{max_length}.nextFullBar() * TimePos::ticksPerBar();
}




Note * MidiClip::addNote( const Note & _new_note, const bool _quant_pos )
{
	auto new_note = _new_note.clone();
	if (_quant_pos && gui::getGUI()->pianoRoll())
	{
		new_note->quantizePos(gui::getGUI()->pianoRoll()->quantization());
	}

	instrumentTrack()->lock();
	m_notes.insert(std::ranges::upper_bound(m_notes, new_note, Note::lessThan), new_note);
	instrumentTrack()->unlock();

	checkType();
	updateLength();

	emit dataChanged();

	return new_note;
}




NoteVector::const_iterator MidiClip::removeNote(NoteVector::const_iterator it)
{
	instrumentTrack()->lock();
	delete *it;
	auto new_it = m_notes.erase(it);
	instrumentTrack()->unlock();

	checkType();
	updateLength();

	emit dataChanged();
	return new_it;
}

NoteVector::const_iterator MidiClip::removeNote(Note* note)
{
	instrumentTrack()->lock();

	auto it = std::ranges::find(m_notes, note);
	if (it != m_notes.end())
	{
		delete *it;
		it = m_notes.erase(it);
	}

	instrumentTrack()->unlock();

	checkType();
	updateLength();

	emit dataChanged();
	return it;
}


// Returns a pointer to the note at specified step, or nullptr if note doesn't exist
Note * MidiClip::noteAtStep(int step)
{
	for (const auto& note : m_notes)
	{
		if (note->pos() == TimePos::stepPosition(step)
			&& note->type() == Note::Type::Step)
		{
			return note;
		}
	}
	return nullptr;
}



void MidiClip::rearrangeAllNotes()
{
	// sort notes by start time
	std::ranges::sort(m_notes, Note::lessThan);
}



void MidiClip::clearNotes()
{
	instrumentTrack()->lock();
	for (const auto& note : m_notes)
	{
		delete note;
	}
	m_notes.clear();
	instrumentTrack()->unlock();

	checkType();
	updateLength();
	emit dataChanged();
}




Note * MidiClip::addStepNote( int step )
{
	Note stepNote = Note(TimePos(DefaultTicksPerBar / 16), TimePos::stepPosition(step));
	stepNote.setType(Note::Type::Step);

	return addNote(stepNote, false);
}




void MidiClip::setStep( int step, bool enabled )
{
	if( enabled )
	{
		if ( !noteAtStep( step ) )
		{
			addStepNote( step );
		}
		return;
	}

	while( Note * note = noteAtStep( step ) )
	{
		removeNote( note );
	}
}



void MidiClip::reverseNotes(const NoteVector& notes)
{
	if (notes.empty()) { return; }

	addJournalCheckPoint();

	// Find the very first start position and the very last end position of all the notes.
	TimePos firstPos = (*std::ranges::min_element(notes, Note::lessThan))->pos();
	TimePos lastPos = (*std::ranges::max_element(notes, {}, [](const Note* n) { return n->endPos(); }))->endPos();

	for (auto note : notes)
	{
		TimePos newStart = lastPos - (note->pos() - firstPos) - note->length();
		note->setPos(newStart);
	}

	rearrangeAllNotes();
	emit dataChanged();
}



void MidiClip::splitNotes(const NoteVector& notes, TimePos pos)
{
	if (notes.empty()) { return; }

	addJournalCheckPoint();

	for (const auto& note : notes)
	{
		int leftLength = pos.getTicks() - note->pos();
		int rightLength = note->length() - leftLength;

		// Split out of bounds
		if (leftLength <= 0 || rightLength <= 0)
		{
			continue;
		}

		// Reduce note length
		note->setLength(leftLength);

		// Add new note with the remaining length
		Note newNote = Note(*note);
		newNote.setLength(rightLength);
		newNote.setPos(note->pos() + leftLength);

		addNote(newNote, false);
	}
}

void MidiClip::splitNotesAlongLine(const NoteVector notes, TimePos pos1, int key1, TimePos pos2, int key2, bool deleteShortEnds)
{
	if (notes.empty()) { return; }

	// Don't split if the line is horitzontal
	if (key1 == key2) { return; }

	addJournalCheckPoint();

	const auto slope = 1.f * (pos2 - pos1) / (key2 - key1);
	const auto& [minKey, maxKey] = std::minmax(key1, key2);

	for (const auto& note : notes)
	{
		// Skip if the key is <= to minKey, since the line is drawn from the top of minKey to the top of maxKey, but only passes through maxKey - minKey - 1 total keys.
		if (note->key() <= minKey || note->key() > maxKey) { continue; }

		// Subtracting 0.5 to get the line's intercept at the "center" of the key, not the top.
		const TimePos keyIntercept = slope * (note->key() - 0.5 - key1) + pos1;
		if (note->pos() < keyIntercept && note->endPos() > keyIntercept)
		{
			auto newNote1 = Note{*note};
			newNote1.setLength(keyIntercept - note->pos());

			auto newNote2 = Note{*note};
			newNote2.setPos(keyIntercept);
			newNote2.setLength(note->endPos() - keyIntercept);

			if (deleteShortEnds)
			{
				addNote(newNote1.length() >= newNote2.length() ? newNote1 : newNote2, false);
			}
			else
			{
				addNote(newNote1, false);
				addNote(newNote2, false);
			}

			removeNote(note);
		}
	}
}



void MidiClip::setType( Type _new_clip_type )
{
	if( _new_clip_type == Type::BeatClip ||
				_new_clip_type == Type::MelodyClip )
	{
		m_clipType = _new_clip_type;
	}
}




void MidiClip::checkType()
{
	// If all notes are StepNotes, we have a BeatClip
	const auto beatClip = std::ranges::all_of(m_notes, [](auto note) { return note->type() == Note::Type::Step; });

	setType(beatClip ? Type::BeatClip : Type::MelodyClip);
}


void MidiClip::exportToXML(QDomDocument& doc, QDomElement& midiClipElement, bool onlySelectedNotes)
{
	midiClipElement.setAttribute("type", static_cast<int>(m_clipType));
	midiClipElement.setAttribute("name", name());
	midiClipElement.setAttribute("autoresize", QString::number(getAutoResize()));
	midiClipElement.setAttribute("off", startTimeOffset());
	
	if (const auto& c = color())
	{
		midiClipElement.setAttribute("color", c->name());
	}
	// as the target of copied/dragged MIDI clip is always an existing
	// MIDI clip, we must not store actual position, instead we store -1
	// which tells loadSettings() not to mess around with position
	if (midiClipElement.parentNode().nodeName() == "clipboard" ||
			midiClipElement.parentNode().nodeName() == "dnddata")
	{
		midiClipElement.setAttribute("pos", -1);
	}
	else
	{
		midiClipElement.setAttribute("pos", startPosition());
	}
	midiClipElement.setAttribute("muted", isMuted());
	midiClipElement.setAttribute("steps", m_steps);
	midiClipElement.setAttribute("len", length());
	if (isLooped()) { midiClipElement.setAttribute("looplen", m_loopLength); }
	if (isLinked()) { midiClipElement.setAttribute("link", linkId()); }

	// now save settings of all notes
	for (auto& note : m_notes)
	{
		if (!onlySelectedNotes || note->selected())
		{
			note->saveState(doc, midiClipElement);
		}
	}

	// Custom (PtH-LMMS): the other variants. "metadata" makes older versions (and the note loop) skip it;
	// they simply get the active variant as the clip's notes.
	if (!onlySelectedNotes && m_variants.size() > 1)
	{
		QDomElement variants = doc.createElement("variants");
		variants.setAttribute("metadata", 1);
		variants.setAttribute("active", m_activeVariant);
		variants.setAttribute("count", static_cast<int>(m_variants.size()));
		for (int i = 0; i < static_cast<int>(m_variants.size()); ++i)
		{
			if (i == m_activeVariant) { continue; }
			QDomElement variant = doc.createElement("variant");
			variant.setAttribute("index", i);
			for (const auto& note : m_variants[i]) { note->saveState(doc, variant); }
			variants.appendChild(variant);
		}
		midiClipElement.appendChild(variants);
	}
}


void MidiClip::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	exportToXML(_doc, _this);
}




void MidiClip::loadSettings( const QDomElement & _this )
{
	m_clipType = static_cast<Type>( _this.attribute( "type"
								).toInt() );
	setName( _this.attribute( "name" ) );

	if (_this.hasAttribute("color"))
	{
		setColor(QColor{_this.attribute("color")});
	}

	if( _this.attribute( "pos" ).toInt() >= 0 )
	{
		movePosition( _this.attribute( "pos" ).toInt() );
	}
	if (static_cast<bool>(_this.attribute("muted").toInt()) != isMuted())
	{
		toggleMute();
	}

	clearNotes();

	QDomNode node = _this.firstChild();
	while( !node.isNull() )
	{
		if( node.isElement() &&
			!node.toElement().attribute( "metadata" ).toInt() )
		{
			auto n = new Note;
			n->restoreState( node.toElement() );
			m_notes.push_back( n );
		}
		node = node.nextSibling();
        }

	// Custom (PtH-LMMS): variants
	for (auto& variant : m_variants)
	{
		for (const auto& note : variant) { delete note; }
	}
	m_variants.clear();
	m_activeVariant = 0;
	if (const QDomElement variants = _this.firstChildElement("variants"); !variants.isNull())
	{
		const int count = std::clamp(variants.attribute("count").toInt(), 0, 26);
		if (count > 1)
		{
			m_variants.resize(count);
			m_activeVariant = std::clamp(variants.attribute("active").toInt(), 0, count - 1);
			for (auto v = variants.firstChildElement("variant"); !v.isNull(); v = v.nextSiblingElement("variant"))
			{
				const int index = v.attribute("index", "-1").toInt();
				if (index < 0 || index >= count || index == m_activeVariant) { continue; }
				for (auto n = v.firstChildElement(); !n.isNull(); n = n.nextSiblingElement())
				{
					auto note = new Note;
					note->restoreState(n);
					m_variants[index].push_back(note);
				}
			}
		}
	}

	m_steps = _this.attribute( "steps" ).toInt();
	if( m_steps == 0 )
	{
		m_steps = TimePos::stepsPerBar();
	}

	checkType();

	int len = _this.attribute("len").toInt();
	if (len <= 0)
	{
		// TODO: Handle with an upgrade method
		updateLength();
	}
	else
	{
		changeLength(len);
	}
	
	setAutoResize(_this.attribute("autoresize", "1").toInt());
	setStartTimeOffset(_this.attribute("off").toInt());
	m_loopLength = std::max(0, _this.attribute("looplen", "0").toInt());
	setLinkId(_this.attribute("link"));

	emit dataChanged();
}




QString MidiClip::variantName(int index)
{
	return index >= 0 && index < 26 ? QString(QChar('A' + index)) : QString::number(index + 1);
}




void MidiClip::setActiveVariant(int index)
{
	const int count = variantCount();
	if (count <= 1) { return; }
	index = ((index % count) + count) % count; // rotate
	if (index == m_activeVariant) { return; }

	// swap under the track lock: the audio thread reads m_notes while playing
	instrumentTrack()->lock();
	m_variants[m_activeVariant] = std::move(m_notes);
	m_notes = std::move(m_variants[index]);
	m_variants[index].clear();
	m_activeVariant = index;
	instrumentTrack()->unlock();

	checkType();
	emit dataChanged();
	Engine::getSong()->setModified();
}




void MidiClip::addVariant(bool copyActive)
{
	if (variantCount() >= 26) { return; }
	if (m_variants.empty()) { m_variants.resize(1); } // slot of A (active, notes in m_notes)
	NoteVector notes;
	if (copyActive)
	{
		for (const auto& note : m_notes) { notes.push_back(note->clone()); }
	}
	m_variants.push_back(std::move(notes));
	setActiveVariant(static_cast<int>(m_variants.size()) - 1);
}




void MidiClip::removeActiveVariant()
{
	if (variantCount() <= 1) { return; }
	instrumentTrack()->lock();
	for (const auto& note : m_notes) { delete note; }
	m_notes.clear();
	m_variants.erase(m_variants.begin() + m_activeVariant);
	m_activeVariant = std::min(m_activeVariant, static_cast<int>(m_variants.size()) - 1);
	m_notes = std::move(m_variants[m_activeVariant]);
	m_variants[m_activeVariant].clear();
	if (m_variants.size() == 1) { m_variants.clear(); m_activeVariant = 0; }
	instrumentTrack()->unlock();

	checkType();
	emit dataChanged();
	Engine::getSong()->setModified();
}




MidiClip *  MidiClip::previousMidiClip() const
{
	return adjacentMidiClipByOffset(-1);
}




MidiClip *  MidiClip::nextMidiClip() const
{
	return adjacentMidiClipByOffset(1);
}




MidiClip * MidiClip::adjacentMidiClipByOffset(int offset) const
{
	auto& clips = m_instrumentTrack->getClips();
	int clipNum = m_instrumentTrack->getClipNum(this) + offset;
	if (clipNum < 0 || static_cast<size_t>(clipNum) >= clips.size()) { return nullptr; }
	return dynamic_cast<MidiClip*>(clips[clipNum]);
}




void MidiClip::clear()
{
	addJournalCheckPoint();
	clearNotes();
}




void MidiClip::addSteps()
{
	m_steps += TimePos::stepsPerBar();
	updateLength();
	emit dataChanged();
}

void MidiClip::cloneSteps()
{
	int oldLength = m_steps;
	m_steps *= 2; // cloning doubles the track
	for(int i = 0; i < oldLength; ++i )
	{
		Note *toCopy = noteAtStep( i );
		if( toCopy )
		{
			setStep( oldLength + i, true );
			Note *newNote = noteAtStep( oldLength + i );
			newNote->setKey( toCopy->key() );
			newNote->setLength( toCopy->length() );
			newNote->setPanning( toCopy->getPanning() );
			newNote->setVolume( toCopy->getVolume() );
		}
	}
	updateLength();
	emit dataChanged();
}




void MidiClip::removeSteps()
{
	int n = TimePos::stepsPerBar();
	if( n < m_steps )
	{
		for( int i = m_steps - n; i < m_steps; ++i )
		{
			setStep( i, false );
		}
		m_steps -= n;
		updateLength();
		emit dataChanged();
	}
}




gui::ClipView * MidiClip::createView( gui::TrackView * _tv )
{
	return new gui::MidiClipView( this, _tv );
}




void MidiClip::updatePatternTrack()
{
	if (getTrack()->trackContainer() == Engine::patternStore())
	{
		Engine::patternStore()->updatePatternTrack(this);
	}

	if (gui::getGUI() != nullptr
		&& gui::getGUI()->pianoRoll()
		&& gui::getGUI()->pianoRoll()->currentMidiClip() == this)
	{
		gui::getGUI()->pianoRoll()->update();
	}
}




bool MidiClip::empty()
{
	for (const auto& note : m_notes)
	{
		if (note->length() != 0)
		{
			return false;
		}
	}
	return true;
}




void MidiClip::changeTimeSignature()
{
	TimePos last_pos = TimePos::ticksPerBar() - 1;
	for (const auto& note : m_notes)
	{
		if (note->length() < 0 && note->pos() > last_pos)
		{
			last_pos = note->pos() + TimePos::ticksPerBar() / TimePos::stepsPerBar();
		}
	}
	last_pos = last_pos.nextFullBar() * TimePos::ticksPerBar();
	m_steps = std::max<tick_t>(TimePos::stepsPerBar(),
				last_pos.getBar() * TimePos::stepsPerBar());
	updateLength();
}


} // namespace lmms
