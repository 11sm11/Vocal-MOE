// Embedded self-contained web chat served at GET /remote and GET /remote/.
// Built from server/remote.html via server/embed_remote.cmake as a C++ byte array (MSVC C2026-safe).
#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bmoe::server {

// The raw UTF-8 HTML document for /remote.
std::string_view remote_page_html();

// Security headers for 200 responses to /remote and /remote/: keeps strict same-origin isolation
// while allowing only the exact SHA-256 hashes of the embedded <style> and <script> blocks (no
// 'unsafe-inline', and the main UI's security_headers() stays untouched).
const std::vector<std::pair<std::string, std::string>> & remote_security_headers();

} // namespace bmoe::server
