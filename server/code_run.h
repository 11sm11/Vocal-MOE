// Vocal MOE: running a Python code block from a chat message (the code block's Run button), and
// listing and downloading the files of a conversation's workspace (the Files button).
#pragma once

#include <atomic>
#include <string>
#include <vector>

namespace bmoe::server {

// What one run of a code block did.
struct CodeRunResult {
    bool started = false;   // false: `error` says why nothing ran
    int exit_code = -1;     // the program's own; -1 when it was killed or did not end on its own
    bool timed_out = false; // ended by the time limit
    bool stopped = false;   // ended by POST /api/code/stop
    bool truncated = false; // stdout or stderr passed the output cap
    std::string out;        // stdout
    std::string err;        // stderr
    std::string error;      // why it did not start
};

// Runs `python <script>` in `cwd` with PYTHONIOENCODING=utf-8 and stdin closed, stdout and stderr
// captured apart. The program and everything it starts are one process group (a job on Windows),
// ended whole when `timeout_s` passes or `stop` turns true. Blocks until it ends.
CodeRunResult run_python_script(const std::string & script,
                               const std::string & cwd,
                               int timeout_s,
                               size_t max_output,
                               const std::atomic<bool> & stop);

// One file of a workspace listing.
struct WorkspaceFile {
    std::string path; // relative to the workspace, '/'-separated
    unsigned long long size = 0;
    long long mtime = 0; // seconds since the epoch
};

// The regular files under `root`, recursively, skipping .git, node_modules, __pycache__, .venv and
// venv folders and never following a folder link, at most `limit` files. Newest first.
std::vector<WorkspaceFile> list_workspace_files(const std::string & root, size_t limit, bool & truncated);

} // namespace bmoe::server
