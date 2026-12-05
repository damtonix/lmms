/*
 * MidiClip.h - declaration of class MidiClip, which contains all information
 *              about a clip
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

#ifndef LMMS_MIDI_CLIP_H
#define LMMS_MIDI_CLIP_H

#include "Clip.h"
#include "Note.h"


namespace lmms
{


class InstrumentTrack;

namespace gui
{
class MidiClipView;
}


class LMMS_EXPORT MidiClip : public Clip
{
	Q_OBJECT
public:
	enum class Type
	{
		BeatClip,
		MelodyClip
	} ;

	MidiClip( InstrumentTrack* instrumentTrack );
	~MidiClip() override;

	void init();

	void updateLength() override;

	// -- Custom: virtual loop ------------------------
	//! Length (in ticks, note time) of the original part that is repeated; 0 = no loop
	tick_t loopLength() const { return m_loopLength; }
	void setLoopLength(tick_t length);
	bool isLooped() const { return m_loopLength > 0; }
	//! Move all notes by @p delta ticks
	void shiftContent(int delta);
	//! Custom: drop notes that start at or after the loop end (after the loop was shortened)
	void trimToLoop();
	//! Custom: notes added behind the loop end no longer grow the loop (they stay silent); these fit it
	bool hasNotesBeyondLoop() const;
	//! loop length that holds all notes (full bars), 0 without notes
	tick_t loopLengthForNotes() const;
	//! grow the loop so that it holds all notes (never shrinks it)
	void fitLoopToNotes();
	//! End of the editable note range (note time): the loop length if looped, else the clip end
	TimePos noteRangeEnd() const;
	// ------------------------------------------------

	// note management
	Note * addNote( const Note & _new_note, const bool _quant_pos = true );

	NoteVector::const_iterator removeNote(NoteVector::const_iterator it);
	NoteVector::const_iterator removeNote(Note* note);

	Note * noteAtStep( int _step );

	void rearrangeAllNotes();
	void clearNotes();

	inline const NoteVector & notes() const
	{
		return m_notes;
	}

	Note * addStepNote( int step );
	void setStep( int step, bool enabled );

	//! Horizontally flip the positions of the given notes.
	void reverseNotes(const NoteVector& notes);

	// Split the list of notes on the given position
	void splitNotes(const NoteVector& notes, TimePos pos);

	// Split the list of notes along a line
	void splitNotesAlongLine(const NoteVector notes, TimePos pos1, int key1, TimePos pos2, int key2, bool deleteShortEnds);

	// clip-type stuff
	inline Type type() const
	{
		return m_clipType;
	}


	// next/previous track based on position in the containing track
	MidiClip * previousMidiClip() const;
	MidiClip * nextMidiClip() const;

	// settings-management
	void exportToXML(QDomDocument& doc, QDomElement& midiClipElement, bool onlySelectedNotes = false);
	void saveSettings( QDomDocument & _doc, QDomElement & _parent ) override;
	void loadSettings( const QDomElement & _this ) override;
	inline QString nodeName() const override
	{
		return "midiclip";
	}

	inline InstrumentTrack * instrumentTrack() const
	{
		return m_instrumentTrack;
	}

	bool empty();


	gui::ClipView * createView( gui::TrackView * _tv ) override;

	MidiClip* clone() override
	{
		return new MidiClip(*this);
	}


	using Model::dataChanged;

	//! Custom (PtH-LMMS): variants A, B, C ... of the clip's notes; the active one lives in m_notes
	int variantCount() const { return std::max<int>(1, static_cast<int>(m_variants.size())); }
	int activeVariant() const { return m_activeVariant; }
	void setActiveVariant(int index);
	//! Adds a variant after the last one (copy of the active one or empty) and activates it
	void addVariant(bool copyActive);
	//! Deletes the active variant (not the last remaining one)
	void removeActiveVariant();
	static QString variantName(int index);

public slots:
	void addSteps();
	void cloneSteps();
	void removeSteps();
	void clear();

protected:
	MidiClip( const MidiClip& other );
	void updatePatternTrack();

protected slots:
	void changeTimeSignature();


private:
	TimePos beatClipLength() const;

	void setType( Type _new_clip_type );
	void checkType();

	void resizeToFirstTrack();

	InstrumentTrack * m_instrumentTrack;

	Type m_clipType;

	// data-stuff
	NoteVector m_notes;
	int m_steps;
	tick_t m_loopLength = 0; //!< Custom: virtual loop
	//! Custom: notes of all variants; the slot of the active variant is empty (its notes are m_notes).
	//! Empty vector = no variants (just A).
	std::vector<NoteVector> m_variants;
	int m_activeVariant = 0;

	MidiClip * adjacentMidiClipByOffset(int offset) const;

	friend class gui::MidiClipView;


signals:
	void destroyedMidiClip( lmms::MidiClip* );
} ;


} // namespace lmms

#endif // LMMS_MIDI_CLIP_H
