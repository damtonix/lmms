/*
 * MidiPortMenu.cpp - a menu for subscribing a MidiPort to several external
 *                      MIDI ports
 *
 * Copyright (c) 2008-2009 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "MidiPortMenu.h"

#include <QCursor>
#include <QTimer>

#include "AudioEngine.h"
#include "Engine.h"
#include "MidiClient.h"
#include "TextFloat.h"
#include "embed.h"

namespace lmms::gui
{


MidiPortMenu::MidiPortMenu( MidiPort::Mode _mode ) :
	ModelView( nullptr, this ),
	m_mode( _mode )
{
	connect( this, SIGNAL(triggered(QAction*)),
			this, SLOT(activatedPort(QAction*)));
}





void MidiPortMenu::modelChanged()
{
	auto mp = castModel<MidiPort>();
	if( m_mode == MidiPort::Mode::Input )
	{
		connect( mp, SIGNAL(readablePortsChanged()),
				this, SLOT(updateMenu()));
	}
	else if( m_mode == MidiPort::Mode::Output )
	{
		connect( mp, SIGNAL(writablePortsChanged()),
				this, SLOT(updateMenu()));
	}
	updateMenu();
}




void MidiPortMenu::activatedPort( QAction * _item )
{
	if (_item->data().toString() == "rescan")
	{
		// (later: the rescan rebuilds this menu, which deletes the triggered action)
		QTimer::singleShot(0, [] { rescanDevices(); });
		return;
	}
	if( m_mode == MidiPort::Mode::Input )
	{
		castModel<MidiPort>()->subscribeReadablePort( _item->text(),
							_item->isChecked() );
	}
	else if( m_mode == MidiPort::Mode::Output )
	{
		castModel<MidiPort>()->subscribeWritablePort( _item->text(),
							_item->isChecked() );
	}
}




void MidiPortMenu::updateMenu()
{
	auto mp = castModel<MidiPort>();
	const MidiPort::Map & map = ( m_mode == MidiPort::Mode::Input ) ?
				mp->readablePorts() : mp->writablePorts();
	clear();
	for( MidiPort::Map::ConstIterator it = map.begin();
							it != map.end(); ++it )
	{
		QAction * a = addAction( it.key() );
		a->setCheckable( true );
		a->setChecked( it.value() );
	}
	// Custom (PtH-LMMS): find a device that was plugged in or switched on after the start
	const auto client = Engine::audioEngine()->midiClient();
	if (client != nullptr && client->canRescanDevices())
	{
		if (map.isEmpty())
		{
			addAction(tr("(kein MIDI-Ger\xc3\xa4t gefunden)"))->setEnabled(false);
		}
		addSeparator();
		auto rescan = addAction(embed::getIconPixmap("reload"), tr("MIDI-Ger\xc3\xa4te neu einlesen"));
		rescan->setData("rescan");
	}
}




void MidiPortMenu::rescanDevices()
{
	const auto client = Engine::audioEngine()->midiClient();
	if (client == nullptr) { return; }
	if (!client->canRescanDevices())
	{
		TextFloat::displayMessage(tr("MIDI-Ger\xc3\xa4te"),
			tr("Dieser MIDI-Treiber aktualisiert die Ger\xc3\xa4teliste selbst."),
			embed::getIconPixmap("midi_tab"), 3000);
		return;
	}
	client->rescanDevices();
	const auto inputs = client->readablePorts();
	const auto outputs = client->writablePorts();
	const auto list = [](const QStringList& names) {
		return names.isEmpty() ? tr("keine") : names.join(", ");
	};
	TextFloat::displayMessage(tr("MIDI-Ger\xc3\xa4te neu eingelesen"),
		tr("Eing\xc3\xa4nge: %1\nAusg\xc3\xa4nge: %2").arg(list(inputs), list(outputs)),
		embed::getIconPixmap("midi_tab"), 5000);
}


} // namespace lmms::gui


