#include "code_run.h"

#include "platform.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <system_error>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
extern char ** environ;
#endif

namespace fs = std::filesystem;

namespace bmoe::server {

namespace {

constexpr int k_poll_ms = 50;

// Keeps at most `max_output` bytes of a stream; the rest is read and dropped.
void keep(std::string & dst, const char * buf, size_t n, size_t max_output, bool & truncated) {
    if (dst.size() >= max_output) {
        if (n > 0) truncated = true;
        return;
    }
    const size_t room = max_output - dst.size();
    dst.append(buf, std::min(room, n));
    if (n > room) truncated = true;
}

std::string python_program() {
    std::string p = platform::find_program("python");
#if !defined(_WIN32)
    if (p.empty()) p = platform::find_program("python3");
#endif
    return p;
}

#if defined(_WIN32)
std::wstring widen(const std::string & s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), nullptr, 0);
    std::wstring w((size_t) std::max(n, 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), w.data(), n);
    return w;
}

std::wstring quote_arg(const std::wstring & a) {
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}

// This process's environment with PYTHONIOENCODING=utf-8 set, as a CreateProcessW block.
std::wstring env_block() {
    std::vector<std::wstring> entries;
    if (wchar_t * all = GetEnvironmentStringsW()) {
        for (const wchar_t * e = all; *e; e += wcslen(e) + 1) {
            const std::wstring entry = e;
            std::wstring name = entry.substr(0, entry.find(L'=', 1));
            for (wchar_t & c : name)
                c = (wchar_t) towupper(c);
            if (name == L"PYTHONIOENCODING") continue;
            entries.push_back(entry);
        }
        FreeEnvironmentStringsW(all);
    }
    entries.push_back(L"PYTHONIOENCODING=utf-8");
    std::wstring block;
    for (const std::wstring & e : entries) {
        block += e;
        block += L'\0';
    }
    block += L'\0';
    return block;
}
#endif

} // namespace

CodeRunResult run_python_script(const std::string & script,
                               const std::string & cwd,
                               int timeout_s,
                               size_t max_output,
                               const std::atomic<bool> & stop) {
    CodeRunResult r;
    if (!platform::can_run_commands()) {
        r.error = "this platform does not let the server start a program";
        return r;
    }
    const std::string python = python_program();
    if (python.empty()) {
        r.error = "Python was not found on this computer (looked for python"
#if !defined(_WIN32)
                  " and python3"
#endif
                  " on PATH)";
        return r;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_s);
    const auto overdue = [&] {
        if (stop.load())
            r.stopped = true;
        else if (std::chrono::steady_clock::now() >= deadline)
            r.timed_out = true;
        return r.stopped || r.timed_out;
    };
    bool trunc_out = false, trunc_err = false;

#if defined(_WIN32)
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE out_rd = nullptr, out_wr = nullptr, err_rd = nullptr, err_wr = nullptr;
    const BOOL out_pipe = CreatePipe(&out_rd, &out_wr, &sa, 0);
    const BOOL err_pipe = out_pipe ? CreatePipe(&err_rd, &err_wr, &sa, 0) : FALSE;
    if (!out_pipe || !err_pipe) {
        if (out_pipe) {
            CloseHandle(out_rd);
            CloseHandle(out_wr);
        }
        r.error = "could not create a pipe for Python";
        return r;
    }
    SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = out_wr;
    si.hStdError = err_wr;
    std::wstring line = quote_arg(widen(python)) + L" -u " + quote_arg(widen(script));
    const std::wstring wcwd = widen(cwd);
    std::wstring block = env_block();
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job) SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof(lim));
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                                   CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                                   (LPVOID) block.data(), wcwd.empty() ? nullptr : wcwd.c_str(), &si, &pi);
    CloseHandle(out_wr);
    CloseHandle(err_wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        CloseHandle(out_rd);
        CloseHandle(err_rd);
        if (job) CloseHandle(job);
        r.error = "could not start Python";
        return r;
    }
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    r.started = true;
    char buf[4096];
    bool out_open = true, err_open = true, exited = false;
    while (out_open || err_open || !exited) {
        bool progress = false;
        DWORD avail = 0;
        if (out_open) {
            if (!PeekNamedPipe(out_rd, nullptr, 0, nullptr, &avail, nullptr))
                out_open = false;
            else if (avail > 0) {
                DWORD n = 0;
                if (ReadFile(out_rd, buf, (DWORD) std::min<size_t>(sizeof(buf), avail), &n, nullptr) && n > 0) {
                    keep(r.out, buf, n, max_output, trunc_out);
                    progress = true;
                } else
                    out_open = false;
            }
        }
        if (err_open) {
            if (!PeekNamedPipe(err_rd, nullptr, 0, nullptr, &avail, nullptr))
                err_open = false;
            else if (avail > 0) {
                DWORD n = 0;
                if (ReadFile(err_rd, buf, (DWORD) std::min<size_t>(sizeof(buf), avail), &n, nullptr) && n > 0) {
                    keep(r.err, buf, n, max_output, trunc_err);
                    progress = true;
                } else
                    err_open = false;
            }
        }
        if (!exited && WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) exited = true;
        if (progress) continue;
        if (!exited && overdue()) break;
        // Ended, and nothing more to read right now: a child it left holding a pipe is not waited for.
        if (exited) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(k_poll_ms));
    }
    if (r.stopped || r.timed_out) {
        if (job)
            TerminateJobObject(job, 1);
        else
            TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, INFINITE);
    } else {
        DWORD code = 0;
        WaitForSingleObject(pi.hProcess, INFINITE);
        if (GetExitCodeProcess(pi.hProcess, &code)) r.exit_code = (int) code;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(out_rd);
    CloseHandle(err_rd);
    if (job) CloseHandle(job); // KILL_ON_JOB_CLOSE: whatever the script left running ends here
#else
    int outp[2] = {-1, -1}, errp[2] = {-1, -1};
    if (pipe(outp) != 0 || pipe(errp) != 0) {
        for (int fd : {outp[0], outp[1], errp[0], errp[1]})
            if (fd >= 0) close(fd);
        r.error = "could not create a pipe for Python";
        return r;
    }
    for (int fd : {outp[0], outp[1], errp[0], errp[1]}) fcntl(fd, F_SETFD, FD_CLOEXEC);
    // Everything the child needs is made before fork: between fork and exec only calls that are
    // safe in a copy of a threaded process may be made.
    std::vector<std::string> env_entries;
    for (char ** e = environ; e && *e; ++e) {
        const std::string entry = *e;
        if (entry.compare(0, 17, "PYTHONIOENCODING=") != 0) env_entries.push_back(entry);
    }
    env_entries.push_back("PYTHONIOENCODING=utf-8");
    std::vector<char *> c_env;
    for (std::string & e : env_entries) c_env.push_back(e.data());
    c_env.push_back(nullptr);
    const std::string py_copy = python, script_copy = script, cwd_copy = cwd;
    char * c_argv[] = {const_cast<char *>(py_copy.c_str()), const_cast<char *>("-u"),
                       const_cast<char *>(script_copy.c_str()), nullptr};
    const pid_t pid = fork();
    if (pid < 0) {
        for (int fd : {outp[0], outp[1], errp[0], errp[1]}) close(fd);
        r.error = "could not start a process";
        return r;
    }
    if (pid == 0) {
        setpgid(0, 0);
        if (chdir(cwd_copy.c_str()) != 0) _exit(126);
        const int in = open("/dev/null", O_RDONLY);
        if (in >= 0) dup2(in, 0);
        dup2(outp[1], 1);
        dup2(errp[1], 2);
        execve(c_argv[0], c_argv, c_env.data());
        _exit(127);
    }
    setpgid(pid, pid);
    close(outp[1]);
    close(errp[1]);
    fcntl(outp[0], F_SETFL, fcntl(outp[0], F_GETFL) | O_NONBLOCK);
    fcntl(errp[0], F_SETFL, fcntl(errp[0], F_GETFL) | O_NONBLOCK);
    r.started = true;
    char buf[4096];
    bool out_open = true, err_open = true, reaped = false;
    int status = 0;
    while (out_open || err_open || !reaped) {
        bool progress = false;
        if (out_open) {
            const ssize_t n = read(outp[0], buf, sizeof(buf));
            if (n > 0) {
                keep(r.out, buf, (size_t) n, max_output, trunc_out);
                progress = true;
            } else if (n == 0 || (errno != EAGAIN && errno != EINTR))
                out_open = false;
        }
        if (err_open) {
            const ssize_t n = read(errp[0], buf, sizeof(buf));
            if (n > 0) {
                keep(r.err, buf, (size_t) n, max_output, trunc_err);
                progress = true;
            } else if (n == 0 || (errno != EAGAIN && errno != EINTR))
                err_open = false;
        }
        if (!reaped && waitpid(pid, &status, WNOHANG) == pid) reaped = true;
        if (progress) continue;
        if (!reaped && overdue()) break;
        // Python ended and nothing more is there: a child it left holding a pipe is not waited for.
        if (reaped) break;
        pollfd p[2] = {{outp[0], POLLIN, 0}, {errp[0], POLLIN, 0}};
        poll(p, 2, k_poll_ms);
    }
    close(outp[0]);
    close(errp[0]);
    // The whole group, whatever happened: a script never outlives its run.
    kill(-pid, SIGKILL);
    if (!reaped) waitpid(pid, &status, 0);
    if (!r.stopped && !r.timed_out && WIFEXITED(status)) r.exit_code = WEXITSTATUS(status);
#endif
    r.truncated = trunc_out || trunc_err;
    return r;
}

std::vector<WorkspaceFile> list_workspace_files(const std::string & root, size_t limit, bool & truncated) {
    std::vector<WorkspaceFile> files;
    truncated = false;
    std::error_code ec;
    const fs::path base = fs::canonical(fs::u8path(root), ec);
    if (ec) return files;
    static const char * skip[] = {".git", "node_modules", "__pycache__", ".venv", "venv"};
    fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, ec);
    const fs::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        const fs::directory_entry & e = *it;
        std::error_code se;
        if (e.is_symlink(se)) {
            // A link is listed only when it names a regular file inside the workspace.
            const fs::path real = fs::canonical(e.path(), se);
            if (se || !fs::is_regular_file(real, se)) continue;
            const fs::path rel = real.lexically_relative(base);
            if (rel.empty() || *rel.begin() == "..") continue;
        } else if (e.is_directory(se)) {
            const std::string name = e.path().filename().u8string();
            for (const char * s : skip)
                if (name == s) {
                    it.disable_recursion_pending();
                    break;
                }
            continue;
        } else if (!e.is_regular_file(se)) {
            continue;
        }
        if (files.size() >= limit) {
            truncated = true;
            break;
        }
        WorkspaceFile f;
        f.path = e.path().lexically_relative(base).generic_u8string();
        std::error_code fe;
        f.size = (unsigned long long) fs::file_size(e.path(), fe);
        if (fe) f.size = 0;
        const auto ft = fs::last_write_time(e.path(), fe);
        if (!fe) {
            // file_clock to system_clock, C++17.
            const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                ft - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
            f.mtime = (long long) std::chrono::duration_cast<std::chrono::seconds>(sys.time_since_epoch()).count();
        }
        files.push_back(std::move(f));
    }
    std::stable_sort(files.begin(), files.end(), [](const WorkspaceFile & a, const WorkspaceFile & b) {
        return a.mtime != b.mtime ? a.mtime > b.mtime : a.path < b.path;
    });
    return files;
}

} // namespace bmoe::server
