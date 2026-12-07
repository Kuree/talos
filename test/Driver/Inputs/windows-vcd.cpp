#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <clocale>
#include <string_view>

#pragma comment(lib, "kernel32.lib")

namespace {
struct WaveformReader {
  HANDLE file = INVALID_HANDLE_VALUE;
  bool close() {
    HANDLE old = file;
    file = INVALID_HANDLE_VALUE;
    return old != INVALID_HANDLE_VALUE && CloseHandle(old);
  }
  ~WaveformReader() { close(); }
};
WaveformReader reader;
} // namespace

extern "C" __declspec(dllexport) int hold_fixed_waveform() {
  // A conventional Windows reader that omits delete sharing blocks a swap.
  reader.file = CreateFileW(L"waves.vcd", GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (reader.file == INVALID_HANDLE_VALUE)
    return 0;
  char bytes[1024];
  DWORD count = 0;
  if (!ReadFile(reader.file, bytes, sizeof(bytes), &count, nullptr))
    return 0;
  std::string_view header(bytes, count);
  return header.find("$var reg 8 ! a [7:0] $end") != std::string_view::npos &&
         header.find("$var reg 8 $ twin [7:0] $end") != std::string_view::npos;
}

extern "C" __declspec(dllexport) int has_late_fixed_frame() {
  LARGE_INTEGER start{};
  char bytes[16384];
  DWORD count = 0;
  if (!SetFilePointerEx(reader.file, start, nullptr, FILE_BEGIN) ||
      !ReadFile(reader.file, bytes, sizeof(bytes), &count, nullptr))
    return 0;
  std::string_view trace(bytes, count);
  return trace.find("$var reg 8 $ twin [7:0] $end") != std::string_view::npos &&
         trace.find("\n#258\n") != std::string_view::npos;
}

extern "C" __declspec(dllexport) int release_waveform() {
  return reader.close();
}

extern "C" __declspec(dllexport) int enter_unicode_waveform_directory() {
  constexpr wchar_t directory[] = L"\u0141ukasz";
  return std::setlocale(LC_ALL, ".1252") &&
         CreateDirectoryW(directory, nullptr) && SetCurrentDirectoryW(directory);
}

extern "C" __declspec(dllexport) int leave_unicode_waveform_directory() {
  return std::setlocale(LC_ALL, ".UTF8") && SetCurrentDirectoryW(L"..");
}
