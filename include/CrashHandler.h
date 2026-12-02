/*
 * CrashHandler.h - write a crash log (stack with module offsets) and a session log on Windows
 *
 * Custom (PtH-LMMS): helps tracking down crashes of the Windows build.
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#ifndef LMMS_CRASH_HANDLER_H
#define LMMS_CRASH_HANDLER_H

#include "lmms_export.h"

class QString;

namespace lmms::CrashHandler
{

//! Install the crash handlers and the Qt message handler as early as possible (no-op outside Windows)
LMMS_EXPORT void install(const char* version);

//! Directory for crash logs and the session log, set once the user's LMMS folder is known
LMMS_EXPORT void setLogDirectory(const QString& dir);

} // namespace lmms::CrashHandler

#endif // LMMS_CRASH_HANDLER_H
