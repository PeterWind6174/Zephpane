#include "speaker-lease.h"
#include <windows.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <string>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
struct Handle {
  HANDLE value{};
  Handle() = default;
  Handle(const Handle &) = delete;
  Handle &operator=(const Handle &) = delete;
  void close() {
    if (value)
      CloseHandle(value);
    value = nullptr;
  }
  ~Handle() { close(); }
};
constexpr wchar_t key[] = L"Software\\Zephpane\\Audio";
constexpr wchar_t pending[] = L"RestoreEndpoint";

ComPtr<IAudioEndpointVolume> volume(IMMDevice *device) {
  ComPtr<IAudioEndpointVolume> out;
  if (device)
    device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                     reinterpret_cast<void **>(out.GetAddressOf()));
  return out;
}

// The journal contains only the default endpoint ID and its prior mute bit.
// Never apply it to a different speaker, even if it became the new default.
struct Endpoint {
  Handle gate;
  ComPtr<IMMDeviceEnumerator> devices;
  std::wstring current;
  ComPtr<IAudioEndpointVolume> held;
  bool original{};
  bool open(DWORD timeout) {
    gate.value = CreateMutexW(nullptr, FALSE, L"Local\\Zephpane.Audio.Output.v1");
    const DWORD rc = WaitForSingleObject(gate.value, timeout);
    if (rc != WAIT_OBJECT_0 && rc != WAIT_ABANDONED) {
      gate.close();
      return false;
    }
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&devices))))
      return false;
    wchar_t record[2048]{};
    DWORD size = sizeof(record);
    auto read = RegGetValueW(HKEY_CURRENT_USER, key, pending, RRF_RT_REG_SZ,
                             nullptr, record, &size);
    if (read == ERROR_FILE_NOT_FOUND || read == ERROR_PATH_NOT_FOUND)
      return true;
    if (read != ERROR_SUCCESS || (record[0] != L'0' && record[0] != L'1') || !record[1])
      return false;
    current = record + 1;
    original = record[0] == L'1';
    return restore();
  }
  bool restore() {
    if (current.empty())
      return true;
    if (!held) {
      ComPtr<IMMDevice> device;
      if (SUCCEEDED(devices->GetDevice(current.c_str(), &device)))
        held = volume(device.Get());
    }
    if (!held || FAILED(held->SetMute(original, nullptr))) {
      held.Reset();
      return false;
    }
    const auto cleared = RegDeleteKeyValueW(HKEY_CURRENT_USER, key, pending);
    if (cleared != ERROR_SUCCESS && cleared != ERROR_FILE_NOT_FOUND)
      return false;
    current.clear();
    held.Reset();
    return true;
  }
  bool mute() {
    ComPtr<IMMDevice> device;
    LPWSTR raw{};
    if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) ||
        FAILED(device->GetId(&raw))) {
      restore();
      return false;
    }
    std::wstring id(raw);
    CoTaskMemFree(raw);
    if (id.empty() || id.size() > 2045)
      return false;
    if (current == id && held) {
      BOOL muted{};
      if (SUCCEEDED(held->GetMute(&muted)))
        return muted != FALSE; // Do not fight a physical mute button.
    }
    if (!restore())
      return false;
    auto v = volume(device.Get());
    BOOL muted{};
    if (!v || FAILED(v->GetMute(&muted)))
      return false;
    original = muted != FALSE;
    const auto record = (original ? L"1" : L"0") + id;
    if (RegSetKeyValueW(HKEY_CURRENT_USER, key, pending, REG_SZ, record.c_str(),
                        DWORD((record.size() + 1) * sizeof(wchar_t))) != ERROR_SUCCESS)
      return false;
    current = id;
    held = v;
    if (original || SUCCEEDED(v->SetMute(TRUE, nullptr)))
      return true;
    restore();
    return false;
  }
  ~Endpoint() {
    if (gate.value) {
      restore();
      ReleaseMutex(gate.value);
    }
  }
};
int monitor(HANDLE input, HANDLE output) {
  Endpoint endpoint;
  bool ready = endpoint.open(1000);
  char requested = 'R', previous{};
  ULONGLONG next{};
  for (;;) {
    DWORD pendingBytes{}, n{};
    if (!PeekNamedPipe(input, nullptr, 0, nullptr, &pendingBytes, nullptr))
      break;
    if (pendingBytes) {
      if (!ReadFile(input, &requested, 1, &n, nullptr) || n != 1 ||
          (requested != 'M' && requested != 'R'))
        break;
      next = 0;
    }
    if (GetTickCount64() >= next) {
      const bool ok = ready && (requested == 'M' ? endpoint.mute() : endpoint.restore());
      const char state = ok ? requested : 'E';
      if (state != previous &&
          (!WriteFile(output, &state, 1, &n, nullptr) || n != 1))
        break;
      previous = state;
      next = GetTickCount64() + 450;
    }
    Sleep(30);
  }
  return endpoint.restore() ? 0 : 1;
}
} // namespace

struct SpeakerLease::Impl {
  Handle input, output, child;
  DWORD pid{};
  char requested{'R'};
  State state{State::Starting};
  bool start() {
    SECURITY_ATTRIBUTES attrs{sizeof(attrs), nullptr, TRUE};
    Handle read, write;
    if (!CreatePipe(&read.value, &input.value, &attrs, 0) ||
        !CreatePipe(&output.value, &write.value, &attrs, 0) ||
        !SetHandleInformation(input.value, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(output.value, HANDLE_FLAG_INHERIT, 0))
      return false;
    wchar_t file[32768]{};
    auto count = GetModuleFileNameW(nullptr, file, DWORD(std::size(file)));
    if (!count || count >= std::size(file))
      return false;
    auto command = L"\"" + std::wstring(file) + L"\" --speaker-session";
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = read.value;
    start.StartupInfo.hStdOutput = start.StartupInfo.hStdError = write.value;
    HANDLE inherit[] = {read.value, write.value};
    SIZE_T length{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &length);
    std::vector<unsigned char> list(length);
    start.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(list.data());
    if (!InitializeProcThreadAttributeList(start.lpAttributeList, 1, 0, &length))
      return false;
    PROCESS_INFORMATION pi{};
    const bool ok = UpdateProcThreadAttribute(start.lpAttributeList, 0,
                        PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit),
                        nullptr, nullptr) &&
        CreateProcessW(file, command.data(), nullptr, nullptr, TRUE,
                       EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr,
                       nullptr, &start.StartupInfo, &pi);
    DeleteProcThreadAttributeList(start.lpAttributeList);
    if (!ok)
      return false;
    CloseHandle(pi.hThread);
    child.value = pi.hProcess;
    pid = pi.dwProcessId;
    return true;
  }
  ~Impl() {
    input.close(); // End the lease on ordinary stop as well as session teardown.
    if (child.value && WaitForSingleObject(child.value, 650) == WAIT_OBJECT_0) {
      DWORD code{};
      if (GetExitCodeProcess(child.value, &code) && code != 0)
        SpeakerLease::recover();
    }
  }
};

SpeakerLease::SpeakerLease() : p(std::make_unique<Impl>()) {
  if (!p->start())
    p->state = State::Failed;
}
SpeakerLease::~SpeakerLease() = default;
unsigned long SpeakerLease::process() const { return p->pid; }
SpeakerLease::State SpeakerLease::update(bool mute) {
  if (!p->child.value)
    return State::Failed;
  if (WaitForSingleObject(p->child.value, 0) != WAIT_TIMEOUT) {
    p->child.close();
    p->pid = 0;
    recover();
    return p->state = State::Failed;
  }
  const char request = mute ? 'M' : 'R';
  DWORD n{}, bytes{};
  if (request != p->requested) {
    if (!WriteFile(p->input.value, &request, 1, &n, nullptr) || n != 1)
      return State::Failed;
    p->requested = request;
    p->state = State::Starting;
  }
  while (PeekNamedPipe(p->output.value, nullptr, 0, nullptr, &bytes, nullptr) && bytes) {
    char status{};
    if (!ReadFile(p->output.value, &status, 1, &n, nullptr) || n != 1)
      return State::Failed;
    if (status == request || status == 'E')
      p->state = status == 'E' ? State::Failed : mute ? State::Muted : State::Released;
  }
  return p->state;
}
void SpeakerLease::recover() {
  if (RegGetValueW(HKEY_CURRENT_USER, key, pending, RRF_RT_REG_SZ, nullptr,
                   nullptr, nullptr) == ERROR_SUCCESS) {
    Endpoint endpoint;
    endpoint.open(0);
  }
}
int SpeakerLease::run() {
  const auto in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (GetFileType(in) != FILE_TYPE_PIPE || GetFileType(out) != FILE_TYPE_PIPE ||
      FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
    return 2;
  const int code = monitor(in, out);
  CoUninitialize();
  return code;
}
