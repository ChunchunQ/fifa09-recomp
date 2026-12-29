#pragma once

namespace glue2gpu
{
// Logs every other thread's host stack (Host::logThreadStacks), and appends it to
// regpu_stacks.txt in the working directory.
void LogThreadStacks(const char* why);
// REGPU_PERF: the threads above 5% of a core since the last call (seconds apart), into the log.
void LogBusyThreads(double seconds);
} // namespace glue2gpu
