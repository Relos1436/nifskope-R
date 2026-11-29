/***** BEGIN LICENSE BLOCK *****

BSD License

Copyright (c) 2005-2015, NIF File Format Library and Tools
All rights reserved.

See the LICENSE.md file for the full licence text.

***** END LICENSE BLOCK *****/

#ifndef ACPLOG_H
#define ACPLOG_H

#include <QByteArray>
#include <QCoreApplication>
#include <QDateTime>
#include <QString>

#include <cstdio>

//! @file acplog.h Diagnostic log for the ACP collision work.
//!
//! acpLog() always writes: to acp-log.txt beside the executable, or to
//! NIFSKOPE_ACP_LOG when that names a path. Convex shape generation appends
//! one timestamped line per run.
//!
//! It did not always write. The stage timings were opt-in behind that
//! variable, and the first two times they were wanted the file was empty --
//! nobody launches a GUI with an environment variable set -- which left the
//! numbers only in the Messages window, to be read back by hand or
//! photographed. A diagnostic that has to be armed in advance is missing
//! exactly when something has just gone wrong.
//!
//! acpLogOn() is still that variable, and still gates the chatty events:
//! every claimed key and every nudge edit. Those belong to a session someone
//! is deliberately instrumenting, and they would bury the one line per build
//! that is worth keeping.
//!
//! All of it exists because the things that go wrong here are not
//! reproducible by reading the code: a key that never arrives, a stage that
//! takes ten times as long as the one beside it. Measuring beats guessing,
//! and the measurement has to come from the machine it happens on.

//! Verbose logging: the per-key, per-edit events, off unless asked for.
inline bool acpLogOn()
{
	static const QByteArray	path = qgetenv( "NIFSKOPE_ACP_LOG" );
	return !path.isEmpty();
}

//! Where the log is being written. Never empty.
inline QString acpLogPath()
{
	static const QString	path = []() -> QString {
		QByteArray	env = qgetenv( "NIFSKOPE_ACP_LOG" );
		if ( !env.isEmpty() )
			return QString::fromLocal8Bit( env );
		return QCoreApplication::applicationDirPath() + QLatin1StringView( "/acp-log.txt" );
	}();
	return path;
}

//! Append one timestamped line. Opened and closed per call, so the line is
//! complete on disk the moment it is written: a crash a minute later still
//! leaves everything up to it, and nothing has to be saved or closed first.
inline void acpLog( const QString & s )
{
	static const QByteArray	path = acpLogPath().toLocal8Bit();
	if ( path.isEmpty() )
		return;
	if ( std::FILE * f = std::fopen( path.constData(), "a" ) ) {
		std::fprintf( f, "%s  %s\n",
						QDateTime::currentDateTime().toString( QLatin1StringView( "yyyy-MM-dd HH:mm:ss" ) )
							.toLocal8Bit().constData(),
						s.toLocal8Bit().constData() );
		std::fclose( f );
	}
}

#endif
