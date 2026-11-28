/***** BEGIN LICENSE BLOCK *****

BSD License

Copyright (c) 2005-2015, NIF File Format Library and Tools
All rights reserved.

See the LICENSE.md file for the full licence text.

***** END LICENSE BLOCK *****/

#ifndef ACPLOG_H
#define ACPLOG_H

#include <QByteArray>
#include <QString>

#include <cstdio>

//! @file acplog.h Opt-in diagnostic log for the ACP collision work.
//!
//! Set NIFSKOPE_ACP_LOG to a file path and the collision tools append one line
//! per interesting event to it: key and edit events from the nudge, and stage
//! timings from convex shape generation. With the variable unset -- which is
//! every normal run -- acpLogOn() is false and nothing is opened, written or
//! formatted, so this costs one comparison against a cached value.
//!
//! It exists because the things that go wrong here are not reproducible by
//! reading the code: a key that never arrives, a stage that takes ten times as
//! long as the one next to it. Measuring beats guessing, and the measurement
//! has to come from the machine it happens on.

inline bool acpLogOn()
{
	static const QByteArray	path = qgetenv( "NIFSKOPE_ACP_LOG" );
	return !path.isEmpty();
}

//! Where the log is being written, for saying so on screen. Empty when off.
inline QString acpLogPath()
{
	static const QByteArray	path = qgetenv( "NIFSKOPE_ACP_LOG" );
	return QString::fromLocal8Bit( path );
}

inline void acpLog( const QString & s )
{
	static const QByteArray	path = qgetenv( "NIFSKOPE_ACP_LOG" );
	if ( path.isEmpty() )
		return;
	if ( std::FILE * f = std::fopen( path.constData(), "a" ) ) {
		std::fprintf( f, "%s\n", s.toLocal8Bit().constData() );
		std::fclose( f );
	}
}

#endif
