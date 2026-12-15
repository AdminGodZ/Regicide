// Windows transport for the same line protocol as the POSIX match runner.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>
#include <type_traits>

#include "engine_process.hpp"

namespace match {
namespace {

struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { close(); }
    void close() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
        value = nullptr;
    }
};

// CreateProcess takes a single UTF-16 command line. Quoted arguments need doubled backslashes
// before a literal quote and before the closing quote, including for a path ending in '\'.
std::wstring command_line(const std::vector<std::string>& args) {
    std::wstring cmd;
    for (const auto& arg : args) {
        if (!cmd.empty()) cmd += L' ';
        cmd += L'"';
        std::size_t slashes = 0;
        for (wchar_t c : std::filesystem::path(arg).wstring()) {
            if (c == L'\\') {
                ++slashes;
                continue;
            }
            cmd.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
            slashes = 0;
            cmd += c;
        }
        cmd.append(slashes * 2, L'\\');
        cmd += L'"';
    }
    return cmd;
}

}  // namespace

struct Process::State {
    Handle job, process, input, output;
    std::mutex mutex;
    std::condition_variable ready;
    std::string buffer;
    bool eof = false;
    std::thread reader;

    // Blocking reads on a dedicated thread keep the runner's deadlines independent of the
    // Windows timer tick. The job owns the processes that can hold the write end open.
    void receive() {
        char bytes[4096];
        DWORD n;
        while (ReadFile(output.value, bytes, sizeof bytes, &n, nullptr) && n) {
            std::lock_guard lock(mutex);
            buffer.append(bytes, n);
            ready.notify_one();
        }
        std::lock_guard lock(mutex);
        eof = true;
        ready.notify_one();
    }
};

Process::Process() = default;
Process::~Process() { kill(); }

bool Process::start(const std::vector<std::string>& argv, const std::string& stderr_path, std::string& err) {
    kill();
    if (argv.empty() || argv[0].empty()) {
        err = "empty engine command";
        return false;
    }
    auto state = std::make_unique<State>();
    auto fail = [&](const char* step, DWORD code = GetLastError()) {
        err = std::string(step) + " for " + argv[0] + " (Windows error " + std::to_string(code) + ")";
        return false;
    };
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    Handle in, out, log;
    if (!CreatePipe(&in.value, &state->input.value, &sa, 0) ||
        !CreatePipe(&state->output.value, &out.value, &sa, 0) ||
        !SetHandleInformation(state->input.value, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(state->output.value, HANDLE_FLAG_INHERIT, 0))
        return fail("cannot create engine pipes");
    log.value = CreateFileW(std::filesystem::path(stderr_path).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log.value == INVALID_HANDLE_VALUE) return fail("cannot open engine log");

    // Only these three handles may be inherited. Otherwise another game's child can keep a pipe
    // alive after its writer has exited, and a crashed engine looks like a timeout.
    HANDLE inherited[] = {in.value, out.value, log.value};
    STARTUPINFOEXW info{};
    info.StartupInfo.cb = sizeof info;
    info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    info.StartupInfo.hStdInput = in.value;
    info.StartupInfo.hStdOutput = out.value;
    info.StartupInfo.hStdError = log.value;
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<unsigned char> storage(bytes);
    info.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!bytes || !InitializeProcThreadAttributeList(info.lpAttributeList, 1, 0, &bytes))
        return fail("cannot initialise engine attributes");
    const std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>, decltype(&DeleteProcThreadAttributeList)>
        attrs(info.lpAttributeList, DeleteProcThreadAttributeList);
    if (!UpdateProcThreadAttribute(attrs.get(), 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                   sizeof inherited, nullptr, nullptr))
        return fail("cannot limit handle inheritance");

    // Tal and similar DLLs start their own engine. Put the host in a private job before it runs so
    // stopping it also closes those descendants, even if the match runner itself is interrupted.
    state->job.value = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!state->job.value ||
        !SetInformationJobObject(state->job.value, JobObjectExtendedLimitInformation, &limits, sizeof limits))
        return fail("cannot create engine job");
    PROCESS_INFORMATION pi{};
    auto cmd = command_line(argv);
    if (!CreateProcessW(std::filesystem::path(argv[0]).c_str(), cmd.data(), nullptr, nullptr, TRUE,
                        EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr,
                        &info.StartupInfo, &pi))
        return fail("cannot start engine");
    state->process.value = pi.hProcess;
    Handle thread;
    thread.value = pi.hThread;
    if (!AssignProcessToJobObject(state->job.value, pi.hProcess)) {
        const auto code = GetLastError();
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, INFINITE);
        return fail("cannot assign engine job", code);
    }
    if (ResumeThread(pi.hThread) == DWORD(-1)) return fail("cannot resume engine");
    state->reader = std::thread(&State::receive, state.get());
    state_ = std::move(state);
    return true;
}

bool Process::send(const std::string& line) {
    if (!state_) return false;
    const auto text = line + '\n';
    DWORD n;
    return WriteFile(state_->input.value, text.data(), DWORD(text.size()), &n, nullptr) && n == text.size();
}

Process::Read Process::read_line(std::string& line, Clock::time_point deadline) {
    if (!state_) return Read::Eof;
    auto& s = *state_;
    std::unique_lock lock(s.mutex);
    if (!s.ready.wait_until(lock, deadline, [&] { return s.eof || s.buffer.find('\n') != std::string::npos; }))
        return Read::Timeout;
    const auto nl = s.buffer.find('\n');
    if (nl == std::string::npos) return Read::Eof;
    line = s.buffer.substr(0, nl);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    s.buffer.erase(0, nl + 1);
    return Read::Line;
}

void Process::kill() {
    if (!state_) return;
    state_->input.close();
    state_->job.close();
    WaitForSingleObject(state_->process.value, INFINITE);
    state_->reader.join();
    state_.reset();
}

}  // namespace match
