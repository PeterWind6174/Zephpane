#include "detail.h"
#include <atomic>
#include <bcrypt.h>
#include <dwmapi.h>
#include <memory>
#include <thread>
#include <vector>

namespace zeph::uia::detail {
namespace {
enum ExitCode : DWORD {
  badPipes = 21, badJob = 22, badParent = 23, badFrame = 24, badResult = 25
};

Request decode(const Json &j, const Access &access) {
  try {
    Request r;
    r.op = operation(j.GetNamedString(L"action"));
    for (const auto &item : j)
      require(allowedKey(r.op, item.Key()));
    auto field = [&](const wchar_t *key) {
      if (!j.HasKey(key))
        return std::wstring{};
      auto value = j.GetNamedString(key);
      require(!value.empty());
      return std::wstring(value);
    };
    r.name = field(L"name");
    r.role = field(L"role");
    r.automationId = field(L"automationId");
    if (j.HasKey(L"focused"))
      r.focused = j.GetNamedBoolean(L"focused");
    r.element = field(L"element");
    if (r.op == Op::setValue)
      r.text = std::wstring(j.GetNamedString(L"text"));
    if (r.op == Op::tree) {
      r.depth = 8;
      r.limit = 96;
    }
    if (j.HasKey(L"depth"))
      r.depth = bounded(j.GetNamedNumber(L"depth"), 0, maxDepth);
    if (j.HasKey(L"limit"))
      r.limit = bounded(j.GetNamedNumber(L"limit"), 1, maxNodes);
    r.authorize(access.query, access.input);
    return r;
  } catch (const winrt::hresult_error &) {
    throw Failure{L"invalid-request"};
  }
}

void ensure(bool ok) { require(ok, L"worker-unavailable"); }

std::wstring modulePath(HANDLE process = nullptr) {
  std::wstring path(32768, L'\0');
  DWORD n = static_cast<DWORD>(path.size());
  if (process)
    ensure(QueryFullProcessImageNameW(process, 0, path.data(), &n));
  else
    n = GetModuleFileNameW(nullptr, path.data(), n);
  ensure(n && n < path.size());
  path.resize(n);
  return path;
}

struct Principal {
  struct {
    TOKEN_USER token;
    BYTE sid[SECURITY_MAX_SID_SIZE];
  } user{};
  DWORD integrity{};
  explicit Principal(HANDLE process) {
    HANDLE raw{};
    require(OpenProcessToken(process, TOKEN_QUERY, &raw), L"denied");
    winrt::handle token{raw};
    struct {
      TOKEN_MANDATORY_LABEL label;
      BYTE sid[SECURITY_MAX_SID_SIZE];
    } level{};
    DWORD bytes{};
    require(GetTokenInformation(token.get(), TokenUser, &user, sizeof(user), &bytes) &&
            IsValidSid(user.token.User.Sid) &&
            GetTokenInformation(token.get(), TokenIntegrityLevel, &level,
                                sizeof(level), &bytes) &&
            IsValidSid(level.label.Label.Sid), L"denied");
    auto sid = level.label.Label.Sid;
    auto count = *GetSidSubAuthorityCount(sid);
    require(count > 0, L"denied");
    integrity = *GetSidSubAuthority(sid, count - 1);
  }
};

FILETIME creation(DWORD pid) {
  winrt::handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
  FILETIME birth{}, exit{}, kernel{}, user{};
  require(process && GetProcessTimes(process.get(), &birth, &exit, &kernel, &user),
          L"stale-target");
  Principal target(process.get()), self(GetCurrentProcess());
  require(EqualSid(target.user.token.User.Sid, self.user.token.User.Sid) &&
          target.integrity <= self.integrity &&
          target.integrity < SECURITY_MANDATORY_HIGH_RID, L"denied");
  return birth;
}

RECT bounds(HWND window) {
  RECT result{};
  if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS,
                                   &result, sizeof(result))))
    require(GetWindowRect(window, &result), L"stale-target");
  require(!IsRectEmpty(&result) && MonitorFromRect(&result, MONITOR_DEFAULTTONULL),
          L"not-visible");
  return result;
}

bool ordinaryDesktop(HDESK desktop) {
  wchar_t name[128]{};
  DWORD bytes{};
  return desktop && GetUserObjectInformationW(desktop, UOI_NAME, name,
                                               sizeof(name), &bytes) &&
         _wcsicmp(name, L"Default") == 0;
}

// No stdio buffering, text translation or inherited socket handles.
struct Pipe {
  winrt::handle read, write;
  explicit Pipe(bool childReads) {
    HANDLE r{}, w{};
    ensure(CreatePipe(&r, &w, nullptr, 64 * 1024));
    read = winrt::handle{r};
    write = winrt::handle{w};
    ensure(SetHandleInformation(childReads ? r : w, HANDLE_FLAG_INHERIT,
                                HANDLE_FLAG_INHERIT));
  }
};
bool sendBytes(HANDLE pipe, const void *data, DWORD n) {
  DWORD written{};
  return WriteFile(pipe, data, n, &written, nullptr) && written == n;
}
bool receiveBytes(HANDLE pipe, void *data, DWORD n) {
  auto bytes = static_cast<char *>(data);
  for (DWORD received = 0, count = 0; received < n; received += count) {
    if (!ReadFile(pipe, bytes + received, n - received, &count, nullptr) || !count)
      return false;
  }
  return true;
}

winrt::handle launch(HANDLE group, HANDLE input, HANDLE output, HANDLE cancel) {
  HANDLE inherited[]{input, output, cancel};
  SIZE_T size{};
  InitializeProcThreadAttributeList(nullptr, 2, 0, &size);
  ensure(size != 0);
  std::vector<BYTE> storage(size);
  auto attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
  ensure(InitializeProcThreadAttributeList(attrs, 2, 0, &size));
  struct Cleanup {
    LPPROC_THREAD_ATTRIBUTE_LIST attrs;
    ~Cleanup() { DeleteProcThreadAttributeList(attrs); }
  } cleanup{attrs};
  ensure(UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inherited, sizeof(inherited), nullptr, nullptr));
  // Install the job at creation. If the host dies during CreateProcess, there
  // is no orphan between process creation and AssignProcessToJobObject.
  ensure(UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                   &group, sizeof(group), nullptr, nullptr));
  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput = input;
  startup.StartupInfo.hStdOutput = output;
  startup.StartupInfo.hStdError = output;
  startup.lpAttributeList = attrs;
  auto image = modulePath();
  std::wstring command = L"\"" + image + L"\" --uia-worker";
  PROCESS_INFORMATION pi{};
  ensure(CreateProcessW(image.c_str(), command.data(), nullptr, nullptr, TRUE,
                        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
                        nullptr, nullptr, &startup.StartupInfo, &pi));
  CloseHandle(pi.hThread);
  return winrt::handle{pi.hProcess};
}

Json supervise(Job &job, const std::string &body, bool &started) {
  checkTime(job);
  job.birth = creation(job.pid);
  if (job.scope.content.window)
    job.contentBirth = creation(job.scope.content.pid);
  RECT unspecified{};
  if (EqualRect(&job.scope.frame, &unspecified))
    job.scope.frame = bounds(job.root);
  require(!IsRectEmpty(&job.scope.frame), L"stale-target");
  if (!job.scope.dpi)
    job.scope.dpi = GetDpiForWindow(job.root);
  checkTarget(job);
  static const auto secret = [] {
    std::array<UCHAR, 36> key{};
    ensure(BCryptGenRandom(nullptr, key.data(), static_cast<ULONG>(key.size()),
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0);
    return key;
  }();
  job.key = secret;
  job.bytes = static_cast<uint32_t>(body.size());
  Pipe input(true), output(false);
  winrt::handle group{CreateJobObjectW(nullptr, nullptr)};
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
      JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
  limits.BasicLimitInformation.ActiveProcessLimit = 1;
  limits.ProcessMemoryLimit = 256u * 1024 * 1024;
  ensure(group && SetInformationJobObject(group.get(),
      JobObjectExtendedLimitInformation, &limits, sizeof(limits)));
  auto child = launch(group.get(), input.read.get(), output.write.get(), job.cancel);
  SetHandleInformation(job.cancel, HANDLE_FLAG_INHERIT, 0);
  input.read.close();
  output.write.close();
  checkTime(job);
  started = true;
  // Anonymous pipes are synchronous. Keep both the I/O and UIA calls out of
  // the watchdog so a stuck provider/full pipe cannot extend its deadline.
  std::string reply(maxResult, '\0');
  uint32_t bytes{};
  bool received = false;
  std::jthread io([&] {
    bool sent = sendBytes(input.write.get(), &job, sizeof(job)) &&
                sendBytes(input.write.get(), body.data(), job.bytes);
    input.write.close();
    received = sent && receiveBytes(output.read.get(), &bytes, sizeof(bytes)) &&
               bytes && bytes <= maxResult &&
               receiveBytes(output.read.get(), reply.data(), bytes);
    output.read.close();
  });
  HANDLE signals[]{job.cancel, child.get()};
  auto now = GetTickCount64();
  auto wait = WaitForMultipleObjects(2, signals, FALSE,
      now >= job.deadline ? 0 : static_cast<DWORD>(job.deadline - now));
  if (wait != WAIT_OBJECT_0 + 1) {
    TerminateJobObject(group.get(), 1);
    group.close();
    WaitForSingleObject(child.get(), 250);
  }
  io.join();
  require(wait != WAIT_OBJECT_0, L"cancelled");
  require(wait != WAIT_TIMEOUT, L"timeout");
  DWORD exitCode{};
  ensure(wait == WAIT_OBJECT_0 + 1 && GetExitCodeProcess(child.get(), &exitCode));
  require(exitCode != badPipes, L"worker-pipe");
  require(exitCode != badJob, L"worker-job");
  require(exitCode != badParent, L"worker-parent");
  require(exitCode != badFrame, L"worker-frame");
  require(exitCode != badResult, L"worker-response");
  ensure(received && exitCode == 0);
  checkTime(job);
  reply.resize(bytes);
  auto result = Json::Parse(winrt::to_hstring(reply));
  if (result.GetNamedBoolean(L"ok"))
    checkTarget(job);
  return result;
}

std::atomic_flag busy = ATOMIC_FLAG_INIT;
} // namespace

void checkTarget(const Job &job) {
  checkTime(job);
  auto h = job.root;
  DWORD pid{}, selfSession{}, session{}, cloaked{};
  require(h && job.thread && job.pid &&
          GetWindowThreadProcessId(h, &pid) == job.thread && pid == job.pid &&
          GetAncestor(h, GA_ROOT) == h && h != GetDesktopWindow() &&
          h != GetShellWindow(), L"stale-target");
  auto born = creation(pid);
  require(CompareFileTime(&born, &job.birth) == 0, L"stale-target");
  if (job.scope.content.window) {
    require(job.scope.content == framedContent(h), L"stale-target");
    auto contentBorn = creation(job.providerPid());
    DWORD ownerSession{}, contentSession{};
    require(CompareFileTime(&contentBorn, &job.contentBirth) == 0 &&
            ProcessIdToSessionId(pid, &ownerSession) &&
            ProcessIdToSessionId(job.providerPid(), &contentSession) &&
            ownerSession == contentSession, L"stale-target");
  }
  require(ProcessIdToSessionId(pid, &session) &&
          ProcessIdToSessionId(GetCurrentProcessId(), &selfSession) &&
          session == selfSession && ordinaryDesktop(GetThreadDesktop(job.thread)),
          L"desktop-unavailable");
  HDESK desktop = OpenInputDesktop(0, FALSE,
                                  DESKTOP_READOBJECTS | DESKTOP_SWITCHDESKTOP);
  bool unlocked = ordinaryDesktop(desktop);
  if (desktop)
    CloseDesktop(desktop);
  require(unlocked, L"desktop-unavailable");
  require(IsWindowVisible(h) && !IsIconic(h) &&
          SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked,
                                          sizeof(cloaked))) && !cloaked,
          L"not-visible");
  auto now = bounds(h);
  require(EqualRect(&now, &job.scope.frame) && job.scope.dpi &&
          GetDpiForWindow(h) == job.scope.dpi, L"stale-target");
  checkTime(job);
}
} // namespace zeph::uia::detail

namespace zeph::uia {
using namespace detail;
bool ordinaryProcess(DWORD pid) noexcept {
  try {
    DWORD local{}, remote{};
    if (!pid || !ProcessIdToSessionId(GetCurrentProcessId(), &local) ||
        !ProcessIdToSessionId(pid, &remote) || local != remote)
      return false;
    // creation() also checks the exact user SID and integrity. Inaccessible
    // processes and administrator windows remain outside this path.
    (void)creation(pid);
    return true;
  } catch (...) {
    return false;
  }
}
bool higherIntegrity(DWORD pid) noexcept {
  try {
    winrt::handle process{
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    if (!process)
      return false;
    return Principal(process.get()).integrity >
           Principal(GetCurrentProcess()).integrity;
  } catch (...) {
    return false;
  }
}
std::future<Json> submit(HWND root, DWORD pid, const Json &request,
                         Access access, HANDLE cancelEvent) {
  auto promise = std::make_shared<std::promise<Json>>();
  auto result = promise->get_future();
  if (busy.test_and_set()) {
    promise->set_value(failure(L"busy"));
    return result;
  }
  try {
    require(access.query && access.epoch && access.sourceId && access.geometry,
            L"denied");
    require(request && request.Size() <= 6, L"invalid-request");
    auto body = winrt::to_string(request.Stringify());
    require(body.size() <= maxRequest);
    // Validate the exact frozen object that crosses the private pipe.
    bool write = writes(decode(Json::Parse(winrt::to_hstring(body)), access).op);
    Job job;
    job.parent = GetCurrentProcessId();
    job.deadline = GetTickCount64() + budgetMs;
    job.root = root;
    job.pid = pid;
    job.scope = access;
    HANDLE duplicated{};
    require(cancelEvent && DuplicateHandle(GetCurrentProcess(), cancelEvent,
        GetCurrentProcess(), &duplicated, SYNCHRONIZE, TRUE, 0), L"cancelled");
    winrt::handle event{duplicated};
    job.cancel = event.get();
    checkTime(job);
    DWORD actual{};
    job.thread = GetWindowThreadProcessId(root, &actual);
    require(root && pid && job.thread && actual == pid, L"stale-target");
    std::thread([promise, job, write, body = std::move(body),
                 event = std::move(event)]() mutable {
      bool started = false;
      try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        struct Apartment {
          ~Apartment() { winrt::uninit_apartment(); }
        } apartment;
        Json reply{nullptr};
        try {
          reply = supervise(job, body, started);
        } catch (const Failure &e) {
          reply = failure(e.code, started && write);
        } catch (...) {
          reply = failure(L"worker-unavailable", started && write);
        }
        busy.clear();
        promise->set_value(std::move(reply));
      } catch (...) {
        busy.clear();
        promise->set_exception(std::current_exception());
      }
    }).detach();
  } catch (const Failure &e) {
    busy.clear();
    promise->set_value(failure(e.code));
  } catch (...) {
    busy.clear();
    promise->set_value(failure(L"worker-unavailable"));
  }
  return result;
}

int worker() noexcept {
  try {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    BOOL inJob{};
    ULONG writer{}, reader{};
    if (!IsProcessInJob(GetCurrentProcess(), nullptr, &inJob) || !inJob)
      return badJob;
    if (GetFileType(input) != FILE_TYPE_PIPE ||
        GetFileType(output) != FILE_TYPE_PIPE ||
        !GetNamedPipeClientProcessId(input, &writer) ||
        !GetNamedPipeServerProcessId(output, &reader) || reader != writer ||
        !writer || writer == GetCurrentProcessId())
      return badPipes;
    winrt::handle host{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, writer)};
    if (!host || _wcsicmp(modulePath(host.get()).c_str(), modulePath().c_str()))
      return badParent;
    Job job;
    if (!receiveBytes(input, &job, sizeof(job)) || job.magic != Job{}.magic ||
        !job.bytes || job.bytes > maxRequest || job.parent != writer ||
        !job.scope.query || !job.scope.sourceId || !job.scope.epoch ||
        !job.scope.geometry || job.deadline > GetTickCount64() + budgetMs)
      return badFrame;
    std::string body(job.bytes, '\0');
    if (!receiveBytes(input, body.data(), job.bytes))
      return badFrame;
    Json reply{nullptr};
    bool write = false;
    try {
      checkTarget(job);
      auto r = decode(Json::Parse(winrt::to_hstring(body)), job.scope);
      write = writes(r.op);
      reply = inspect(job, r);
    } catch (const Failure &e) {
      reply = failure(e.code);
    } catch (...) {
      reply = failure(L"provider-error", write);
    }
    auto data = winrt::to_string(reply.Stringify());
    if (data.empty() || data.size() > maxResult)
      return badResult;
    auto count = static_cast<uint32_t>(data.size());
    return sendBytes(output, &count, sizeof(count)) &&
           sendBytes(output, data.data(), count) ? 0 : badResult;
  } catch (...) {
    return badResult;
  }
}
} // namespace zeph::uia
