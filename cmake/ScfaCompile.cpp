// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

/* The program of ScfaCompile.h: what its rules need of the system, on Windows, macOS and Linux. */

#include "ScfaCompile.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <filesystem>
#include <system_error>

extern char** environ; // NOLINT(readability-redundant-declaration): no header of macOS has it
#endif

namespace
{
  using namespace scfa::compile;

#ifdef _WIN32
  using Handle = HANDLE;
  const Handle kNone = nullptr;

  std::wstring Wide(
    const std::string& text
  )
  {
    std::wstring wide(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0), L'\0');
    MultiByteToWideChar(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size())
    );
    return wide;
  }

  std::string Narrow(
    std::wstring_view wide
  )
  {
    const int length = static_cast<int>(wide.size());
    std::string text(WideCharToMultiByte(CP_UTF8, 0, wide.data(), length, nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), length, text.data(), static_cast<int>(text.size()), nullptr, nullptr);
    return text;
  }

  /**
   * One word of a command line, as programs take it apart again:
   * https://learn.microsoft.com/cpp/c-language/parsing-c-command-line-arguments
   */
  std::string Quoted(
    const std::string& word
  )
  {
    if (!word.empty() && word.find_first_of(" \t\"") == std::string::npos) {
      return word;
    }
    std::string quoted = "\"";
    std::size_t slashes = 0;
    for (const char letter : word) {
      if (letter == '"') {
        quoted.append(slashes + 1, '\\');
      }
      slashes = letter == '\\' ? slashes + 1 : 0;
      quoted += letter;
    }
    return quoted.append(slashes, '\\') + '"';
  }

  void Close(
    Handle handle
  )
  {
    CloseHandle(handle);
  }

  bool WriteAll(
    Handle to,
    std::string_view bytes
  )
  {
    while (!bytes.empty()) {
      DWORD written = 0;
      if (!WriteFile(
            to, bytes.data(), static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1 << 20)), &written, nullptr
          )) {
        return false;
      }
      bytes.remove_prefix(written);
    }
    return true;
  }

  /**
   * How many bytes came; 0 at the end, and after a fault, which <whole> tells.
   */
  std::size_t ReadSome(
    Handle from,
    std::vector<char>& into,
    bool& whole
  )
  {
    DWORD read = 0;
    if (ReadFile(from, into.data(), static_cast<DWORD>(into.size()), &read, nullptr)) {
      return read;
    }
    whole = GetLastError() == ERROR_BROKEN_PIPE; // the other end is closed
    return 0;
  }

  Handle Standard(
    bool errors
  )
  {
    return GetStdHandle(errors ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
  }

  std::string GetVariable(
    const char* name
  )
  {
    std::wstring value(GetEnvironmentVariableW(Wide(name).c_str(), nullptr, 0), L'\0');
    value.resize(
      value.empty() ? 0 : GetEnvironmentVariableW(Wide(name).c_str(), value.data(), static_cast<DWORD>(value.size()))
    );
    return Narrow(value);
  }

  void PutVariable(
    const char* name,
    const std::string& value
  )
  {
    SetEnvironmentVariableW(Wide(name).c_str(), Wide(value).c_str());
  }

  /**
   * <path> as Windows takes it when it is longer than 260 letters: whole, and with this mark. clang does the same, so
   * a name that it finds can be looked at here too:
   * https://github.com/llvm/llvm-project/blob/llvmorg-22.1.7/llvm/lib/Support/Windows/Path.inc#L86-L143
   */
  std::wstring Extended(
    const std::string& path
  )
  {
    const std::wstring wide = Wide(path);
    std::wstring whole(GetFullPathNameW(wide.c_str(), 0, nullptr, nullptr), L'\0');
    whole.resize(GetFullPathNameW(wide.c_str(), static_cast<DWORD>(whole.size()), whole.data(), nullptr));
    if (whole.empty() || whole.starts_with(LR"(\\?\)") || whole.starts_with(LR"(\\.\)")) {
      return whole.empty() ? wide : whole;
    }
    return whole.starts_with(LR"(\\)") ? LR"(\\?\UNC)" + whole.substr(1) : LR"(\\?\)" + whole;
  }

  std::fstream OpenFile(
    const std::string& path,
    std::ios::openmode mode
  )
  {
    return std::fstream(Extended(path).c_str(), mode | std::ios::binary);
  }
#else
  using Handle = int;
  constexpr Handle kNone = -1;

  void Close(
    Handle handle
  )
  {
    close(handle);
  }

  bool WriteAll(
    Handle to,
    std::string_view bytes
  )
  {
    while (!bytes.empty()) {
      const ssize_t written = write(to, bytes.data(), bytes.size());
      if (written < 0 && errno != EINTR) {
        return false;
      }
      bytes.remove_prefix(static_cast<std::size_t>(std::max<ssize_t>(written, 0)));
    }
    return true;
  }

  /**
   * How many bytes came; 0 at the end, and after a fault, which <whole> tells.
   */
  std::size_t ReadSome(
    Handle from,
    std::vector<char>& into,
    bool& whole
  )
  {
    ssize_t got = 0;
    do {
      got = read(from, into.data(), into.size());
    } while (got < 0 && errno == EINTR);
    whole = got >= 0;
    return static_cast<std::size_t>(std::max<ssize_t>(got, 0));
  }

  Handle Standard(
    bool errors
  )
  {
    return errors ? STDERR_FILENO : STDOUT_FILENO;
  }

  std::string GetVariable(
    const char* name
  )
  {
    const char* const value = std::getenv(name);
    return value ? value : "";
  }

  void PutVariable(
    const char* name,
    const std::string& value
  )
  {
    setenv(name, value.c_str(), 1);
  }

  std::fstream OpenFile(
    const std::string& path,
    std::ios::openmode mode
  )
  {
    return std::fstream(path, mode | std::ios::binary);
  }
#endif

  enum class Output
  {
    Inherit,
    Text, // a pipe for what it prints, and nothing of its messages
    All,  // one pipe for both
  };

  /**
   * A program that runs. Its pipes are closed with it.
   */
  class Program
  {
  public:
    Program(const Words& command, Output output, bool input);
    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;
    ~Program()
    {
      CloseInput();
      if (mOutput != kNone) {
        Close(mOutput);
      }
      Wait();
    }

    bool Write(
      std::string_view bytes
    )
    {
      return mInput != kNone && WriteAll(mInput, bytes);
    }

    void CloseInput()
    {
      if (mInput != kNone) {
        Close(std::exchange(mInput, kNone));
      }
    }

    /**
     * Hands on all that the program prints.
     */
    void ReadAll(
      const Take& take
    )
    {
      std::vector<char> some(1 << 20);
      while (const std::size_t got = mOutput == kNone ? 0 : ReadSome(mOutput, some, mWhole)) {
        take(std::string_view(some.data(), got));
      }
    }

    /**
     * Its status when it ended, or 1 when it did not start or a signal ended it.
     */
    int Wait();

  private:
    Handle mInput = kNone;
    Handle mOutput = kNone;
    int mStatus = 1;
    bool mWhole = true; // nothing of what it printed is lost
#ifdef _WIN32
    HANDLE mProcess = nullptr;
#else
    pid_t mProcess = -1;
#endif
  };

#ifdef _WIN32
  Program::Program(
    const Words& command,
    Output output,
    bool input
  )
  {
    SECURITY_ATTRIBUTES inherited{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    start.hStdOutput = Standard(false);
    start.hStdError = Standard(true);
    std::vector<HANDLE> theirs;
    bool ready = true;
    if (input && (ready = CreatePipe(&start.hStdInput, &mInput, &inherited, 0))) {
      ready = SetHandleInformation(mInput, HANDLE_FLAG_INHERIT, 0); // else the program would never see the end of it
      theirs.push_back(start.hStdInput);
    }
    if (output != Output::Inherit && ready && (ready = CreatePipe(&mOutput, &start.hStdOutput, &inherited, 1 << 20))) {
      ready = SetHandleInformation(mOutput, HANDLE_FLAG_INHERIT, 0);
      theirs.push_back(start.hStdOutput);
      if (output == Output::All) {
        start.hStdError = start.hStdOutput;
      } else {
        start.hStdError = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &inherited, OPEN_EXISTING, 0, nullptr);
        ready = ready && start.hStdError != INVALID_HANDLE_VALUE;
        if (ready) {
          theirs.push_back(start.hStdError);
        }
      }
    }
    std::string line;
    for (const std::string& word : command) {
      line += (line.empty() ? "" : " ") + Quoted(word);
    }
    std::wstring wide = Wide(line);
    PROCESS_INFORMATION made{};
    if (
      ready &&
      CreateProcessW(Wide(command[0]).c_str(), wide.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &start, &made)
    ) {
      CloseHandle(made.hThread);
      mProcess = made.hProcess;
    }
    std::ranges::for_each(theirs, CloseHandle);
  }

  int Program::Wait()
  {
    if (mProcess) {
      DWORD status = 1;
      WaitForSingleObject(mProcess, INFINITE);
      GetExitCodeProcess(mProcess, &status);
      CloseHandle(std::exchange(mProcess, nullptr));
      mStatus = static_cast<int>(status);
    }
    return mWhole ? mStatus : 1;
  }
#else
  Program::Program(
    const Words& command,
    Output output,
    bool input
  )
  {
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    std::vector<int> theirs;
    const auto pipeTo = [&](int number, int& ours, int which) {
      std::array<int, 2> ends{};
      if (pipe(ends.data()) == 0) {
        ours = ends[1 - which];
        fcntl(ours, F_SETFD, FD_CLOEXEC);
        fcntl(ends[which], F_SETFD, FD_CLOEXEC);
        posix_spawn_file_actions_adddup2(&actions, ends[which], number);
        theirs.push_back(ends[which]);
      }
    };
    if (input) {
      pipeTo(STDIN_FILENO, mInput, 0);
    }
    if (output != Output::Inherit) {
      pipeTo(STDOUT_FILENO, mOutput, 1);
      if (output == Output::All) {
        posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
      } else {
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
      }
    }
    std::vector<char*> words;
    for (const std::string& word : command) {
      words.push_back(const_cast<char*>(word.c_str()));
    }
    words.push_back(nullptr);
    if (posix_spawn(&mProcess, words[0], &actions, nullptr, words.data(), environ) != 0) {
      mProcess = -1;
    }
    posix_spawn_file_actions_destroy(&actions);
    std::ranges::for_each(theirs, Close);
  }

  int Program::Wait()
  {
    if (mProcess > 0) {
      int status = 0;
      while (waitpid(mProcess, &status, 0) < 0 && errno == EINTR) {}
      mProcess = -1;
      mStatus = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }
    return mWhole ? mStatus : 1;
  }
#endif

  /**
   * The state of <path>. A folder is no file here.
   */
  FileState StateOfEntry(
    const std::string& path,
    bool folder
  )
  {
    FileState state;
#ifdef _WIN32
    const HANDLE file = CreateFileW(
      Extended(path).c_str(),
      FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
      nullptr,
      OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS,
      nullptr
    );
    if (file == INVALID_HANDLE_VALUE) {
      return state;
    }
    FILE_ID_INFO id{};
    FILE_BASIC_INFO times{};
    FILE_STANDARD_INFO size{};
    if (
      GetFileInformationByHandleEx(file, FileIdInfo, &id, sizeof(id)) &&
      GetFileInformationByHandleEx(file, FileBasicInfo, &times, sizeof(times)) &&
      GetFileInformationByHandleEx(file, FileStandardInfo, &size, sizeof(size)) && (size.Directory != FALSE) == folder
    ) {
      state.file.first = id.VolumeSerialNumber;
      static_assert(sizeof(state.file.second) == sizeof(id.FileId));
      std::copy_n(id.FileId.Identifier, sizeof(id.FileId), reinterpret_cast<BYTE*>(state.file.second.data()));
      state.written = {size.EndOfFile.QuadPart, times.LastWriteTime.QuadPart, times.ChangeTime.QuadPart, 0, 0};
    }
    CloseHandle(file);
#else
    struct stat found{};
    if (stat(path.c_str(), &found) == 0 && (folder ? S_ISDIR(found.st_mode) : S_ISREG(found.st_mode))) {
#ifdef __APPLE__
      const auto& [written, changed] = std::tie(found.st_mtimespec, found.st_ctimespec);
#else
      const auto& [written, changed] = std::tie(found.st_mtim, found.st_ctim);
#endif
      state.file = {static_cast<std::uint64_t>(found.st_dev), {static_cast<std::uint64_t>(found.st_ino), 1}};
      state.written = {found.st_size, written.tv_sec, written.tv_nsec, changed.tv_sec, changed.tv_nsec};
    }
#endif
    return state;
  }

  class RealSystem final : public System
  {
  public:
    explicit RealSystem(
      std::string ownPath
    )
      : mOwnPath(std::move(ownPath))
    {}

    [[nodiscard]] bool IsWindows() const override
    {
#ifdef _WIN32
      return true;
#else
      return false;
#endif
    }

    FileState StateOf(
      const std::string& path
    ) override
    {
      return StateOfEntry(path, false);
    }

    FileState FolderStateOf(
      const std::string& path
    ) override
    {
      return StateOfEntry(path, true);
    }

    std::string Variable(
      const std::string& name
    ) override
    {
      return GetVariable(name.c_str());
    }

    void SetVariable(
      const std::string& name,
      const std::string& value
    ) override
    {
      PutVariable(name.c_str(), value);
    }

    std::string Load(
      const std::string& path
    ) override
    {
      std::fstream from = OpenFile(path, std::ios::in | std::ios::ate);
      const std::streamoff size = from ? static_cast<std::streamoff>(from.tellg()) : 0;
      std::string bytes(static_cast<std::size_t>(std::max<std::streamoff>(size, 0)), '\0');
      from.seekg(0);
      from.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
      bytes.resize(static_cast<std::size_t>(from.gcount()));
      return bytes;
    }

    Words ConfigurationsIn(
      const std::string& folder
    ) override
    {
      Words files;
#ifdef _WIN32
      WIN32_FIND_DATAW found{};
      const HANDLE search = FindFirstFileW(Extended(folder + "\\*.cfg").c_str(), &found);
      if (search != INVALID_HANDLE_VALUE) {
        do {
          files.push_back(folder + '\\' + Narrow(found.cFileName));
        } while (FindNextFileW(search, &found));
        FindClose(search);
      }
#else
      std::error_code ignored;
      for (const auto& entry : std::filesystem::directory_iterator(folder, ignored)) {
        if (entry.path().extension() == ".cfg") {
          files.push_back(entry.path().string());
        }
      }
#endif
      std::ranges::sort(files);
      return files;
    }

    bool Lock(
      const std::string& path
    ) override
    {
#ifdef _WIN32
      // Windows deletes the file with its last handle, however this process ends. No child gets the handle.
      for (int refused = 0; refused < 250;) {
        const HANDLE file = CreateFileW(
          Extended(path).c_str(),
          GENERIC_WRITE | DELETE,
          0,
          nullptr,
          OPEN_ALWAYS,
          FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
          nullptr
        );
        if (file != INVALID_HANDLE_VALUE) {
          return true;
        }
        if (const DWORD why = GetLastError(); why == ERROR_ACCESS_DENIED) { // so it is said while the file goes, too
          ++refused;
        } else if (why != ERROR_SHARING_VIOLATION) {
          return false;
        }
        Sleep(20);
      }
      return false;
#else
      const int file = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0666);
      return file >= 0 && flock(file, LOCK_EX) == 0;
#endif
    }

    bool Save(
      const std::string& path,
      const std::string& bytes
    ) override
    {
      std::fstream to = OpenFile(path, std::ios::out | std::ios::trunc);
      to << bytes;
      to.close();
      return !to.fail();
    }

    bool Print(
      bool errors,
      const std::string& text
    ) override
    {
      return WriteAll(Standard(errors), text);
    }

    std::string DigestOf(
      const std::function<void(const Take&)>& feed
    ) override
    {
      Program digest({Variable("SCFA_COMPILE_CCACHE"), "--hash-file", "-"}, Output::Text, true);
      bool passedOn = true;
      // To the end, also when the digest failed: for clang a closed pipe is a crash, and it writes a report about it.
      feed([&](std::string_view bytes) {
        passedOn = passedOn && digest.Write(bytes);
      });
      digest.CloseInput();
      std::string said;
      digest.ReadAll([&](std::string_view piece) {
        said += piece;
      });
      said.erase(said.find_last_not_of("\r\n") + 1);
      return digest.Wait() == 0 && passedOn ? said : "";
    }

    int Run(
      const Words& command,
      bool messages,
      const Take& take
    ) override
    {
      Program program(command, messages ? Output::All : Output::Text, false);
      program.ReadAll(take);
      return program.Wait();
    }

    int Run(
      const Words& command
    ) override
    {
      return Program(command, Output::Inherit, false).Wait();
    }

    std::string OwnPath() override
    {
      return mOwnPath;
    }

  private:
    std::string mOwnPath;
  };
} // namespace

#ifdef _WIN32
int wmain(
  int count,
  wchar_t** values
)
{
  std::wstring own(32768, L'\0');
  own.resize(GetModuleFileNameW(nullptr, own.data(), static_cast<DWORD>(own.size())));
  RealSystem system(Narrow(own));
  Words words;
  std::transform(values + 1, values + count, std::back_inserter(words), Narrow);
  return Main(system, std::move(words));
}
#else
int main(
  int count,
  char** values
)
{
  std::signal(SIGPIPE, SIG_IGN); // a digest that ended early is an answer
  RealSystem system(values[0]);  // the build starts it by its whole path
  return Main(system, Words(values + 1, values + count));
}
#endif
