#pragma once
#include <chrono>
#include <ctime>
#ifdef _WIN32
#include <windows.h>

#include <psapi.h>
#else
#include <mach/mach.h>
#endif
using Clock = std::chrono::steady_clock;
static double cpuSeconds() {
#ifdef _WIN32
  FILETIME creation, exit, k, u;
  GetProcessTimes(GetCurrentProcess(), &creation, &exit, &k, &u);
  auto ticks = [](FILETIME f) {
    return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime;
  };
  return (ticks(k) + ticks(u)) / 1e7;
#else
  return double(clock()) / CLOCKS_PER_SEC;
#endif
}
static long long rssKiB() {
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS p{sizeof(p)};
  return GetProcessMemoryInfo(GetCurrentProcess(), &p, sizeof(p))
             ? p.WorkingSetSize / 1024
             : -1;
#else
  mach_task_basic_info_data_t info{};
  mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
  return task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info,
                   &count) == KERN_SUCCESS
             ? info.resident_size / 1024
             : -1;
#endif
}
static double ms(Clock::duration d) {
  return std::chrono::duration<double, std::milli>(d).count();
}
