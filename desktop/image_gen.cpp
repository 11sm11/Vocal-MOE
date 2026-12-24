#include "image_gen.h"

// See server/curl_fetch.cpp: the subprocess header's chdir support is off.
#define SUBPROCESS_HAVE_CWD 0
#include "sheredom/subprocess.h"

#include <chrono>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace bmoe::desktop::images {

namespace {

constexpr const char * kSettingsFile = "vocalmoe_images.json";
constexpr const char * kChatFile = "chats.json";
constexpr const char * kOutputDir = "generated_images";
// What marks a saved image in a generate_image result, so the chat can show it.
constexpr size_t kMaxPrompt = 4000;

std::string read_file(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool write_file(const fs::path & p, const std::string & s) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    const fs::path tmp = fs::u8path(p.u8string() + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << s;
    }
    fs::rename(tmp, p, ec);
    if (ec) {
        fs::remove(p, ec);
        fs::rename(tmp, p, ec);
    }
    return !ec;
}

json parse_json(const std::string & s) {
    return json::parse(s, nullptr, false);
}

std::string trim(const std::string & s) {
    const size_t b = s.find_first_not_of(" \t\r\n\"");
    if (b == std::string::npos) return "";
    const size_t e = s.find_last_not_of(" \t\r\n\"");
    return s.substr(b, e - b + 1);
}

bool known_preset(const std::string & p) {
    return p == "flux2-klein-4b" || p == "z-image-turbo" || p == "custom";
}

json profile_json(const Profile & p) {
    return json{{"diffusion", p.diffusion}, {"vae", p.vae}, {"textEncoder", p.text_encoder}, {"steps", p.steps},
                {"cfg", p.cfg},           {"width", p.width}, {"height", p.height},       {"offload", p.offload}};
}

void profile_from_json(Profile & p, const json & j) {
    if (!j.is_object()) return;
    auto s = [&](const char * k, std::string & v) { if (j.contains(k) && j[k].is_string()) v = j[k].get<std::string>(); };
    s("diffusion", p.diffusion);
    s("vae", p.vae);
    s("textEncoder", p.text_encoder);
    if (j.contains("steps") && j["steps"].is_number_integer()) p.steps = j["steps"].get<int>();
    if (j.contains("cfg") && j["cfg"].is_number()) p.cfg = j["cfg"].get<double>();
    if (j.contains("width") && j["width"].is_number_integer()) p.width = j["width"].get<int>();
    if (j.contains("height") && j["height"].is_number_integer()) p.height = j["height"].get<int>();
    if (j.contains("offload") && j["offload"].is_boolean()) p.offload = j["offload"].get<bool>();
}

json settings_json(const Settings & s) {
    return json{{"enabled", s.enabled},
                {"sdCli", s.sd_cli},
                {"preset", s.preset},
                {"profiles",
                 {{"flux2-klein-4b", profile_json(s.flux2_klein_4b)},
                  {"z-image-turbo", profile_json(s.z_image_turbo)},
                  {"custom", profile_json(s.custom)}}}};
}

std::string number(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%g", v);
    return b;
}

std::string base64(const std::string & in) {
    static const char * t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    o.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const unsigned v = (unsigned char) in[i] << 16 | (unsigned char) in[i + 1] << 8 | (unsigned char) in[i + 2];
        o += t[v >> 18];
        o += t[(v >> 12) & 63];
        o += t[(v >> 6) & 63];
        o += t[v & 63];
    }
    if (i < in.size()) {
        unsigned v = (unsigned char) in[i] << 16;
        const bool two = i + 1 < in.size();
        if (two) v |= (unsigned char) in[i + 1] << 8;
        o += t[v >> 18];
        o += t[(v >> 12) & 63];
        o += two ? t[(v >> 6) & 63] : '=';
        o += '=';
    }
    return o;
}

// A bare file name this folder wrote: letters, digits, dot, dash, underscore, ending in .png.
bool safe_name(const std::string & n) {
    if (n.size() < 5 || n.size() > 120 || n.compare(n.size() - 4, 4, ".png") != 0) return false;
    return n.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == std::string::npos &&
           n.find("..") == std::string::npos;
}

std::string tail(const std::string & s, size_t n) {
    if (s.size() <= n) return s;
    return "..." + s.substr(s.size() - n);
}

} // namespace

const Profile & Settings::active() const {
    if (preset == "z-image-turbo") return z_image_turbo;
    if (preset == "custom") return custom;
    return flux2_klein_4b;
}

Profile & Settings::active() {
    return const_cast<Profile &>(static_cast<const Settings *>(this)->active());
}

std::vector<std::string> command_line(const Settings & s, const std::string & prompt, const std::string & output, long long seed,
                                      const std::string & reference_path) {
    const Profile & p = s.active();
    std::vector<std::string> a{s.sd_cli};
    if (s.preset == "custom" && p.vae.empty() && p.text_encoder.empty()) {
        // A custom model that carries its own VAE and text encoder (SD 1.x, SDXL, ...).
        a.insert(a.end(), {"-m", p.diffusion});
    } else {
        a.insert(a.end(), {"--diffusion-model", p.diffusion});
        if (!p.vae.empty()) a.insert(a.end(), {"--vae", p.vae});
        if (!p.text_encoder.empty()) a.insert(a.end(), {"--llm", p.text_encoder});
    }
    a.insert(a.end(), {"-p", prompt, "--steps", std::to_string(p.steps), "--cfg-scale", number(p.cfg), "-W",
                       std::to_string(p.width), "-H", std::to_string(p.height), "-o", output});
    if (seed >= 0) a.insert(a.end(), {"--seed", std::to_string(seed)});
    if (!reference_path.empty()) a.insert(a.end(), {"-r", reference_path});
    if (p.offload) a.insert(a.end(), {"--offload-to-cpu", "--vae-tiling"});
    return a;
}

ImageGen::ImageGen(std::string data_dir) : data_dir_(std::move(data_dir)) {}

std::string ImageGen::output_dir() const {
    return (fs::u8path(data_dir_) / kOutputDir).u8string();
}

Settings ImageGen::load_locked() const {
    Settings s;
    s.z_image_turbo.steps = 8;
    const std::string text = read_file(fs::u8path(data_dir_) / kSettingsFile);
    if (text.empty()) return s;
    const json j = parse_json(text);
    if (!j.is_object()) return s;
    if (j.contains("enabled") && j["enabled"].is_boolean()) s.enabled = j["enabled"].get<bool>();
    if (j.contains("sdCli") && j["sdCli"].is_string()) s.sd_cli = j["sdCli"].get<std::string>();
    if (j.contains("preset") && j["preset"].is_string() && known_preset(j["preset"].get<std::string>()))
        s.preset = j["preset"].get<std::string>();
    if (j.contains("profiles") && j["profiles"].is_object()) {
        const json & p = j["profiles"];
        if (p.contains("flux2-klein-4b")) profile_from_json(s.flux2_klein_4b, p["flux2-klein-4b"]);
        if (p.contains("z-image-turbo")) profile_from_json(s.z_image_turbo, p["z-image-turbo"]);
        if (p.contains("custom")) profile_from_json(s.custom, p["custom"]);
    }
    return s;
}

json ImageGen::state() const {
    std::lock_guard<std::mutex> lk(m_);
    json s = settings_json(load_locked());
    s["outputDir"] = output_dir();
    return s;
}

bool ImageGen::enabled() const {
    std::lock_guard<std::mutex> lk(m_);
    return load_locked().enabled;
}

json ImageGen::set(const json & patch) {
    if (!patch.is_object()) throw std::runtime_error("expected an object of image generation settings");
    std::lock_guard<std::mutex> lk(m_);
    Settings s = load_locked();
    if (patch.contains("enabled")) {
        if (!patch["enabled"].is_boolean()) throw std::runtime_error("enabled must be true or false");
        s.enabled = patch["enabled"].get<bool>();
    }
    if (patch.contains("sdCli")) {
        if (!patch["sdCli"].is_string()) throw std::runtime_error("sdCli must be a path");
        s.sd_cli = trim(patch["sdCli"].get<std::string>());
    }
    if (patch.contains("preset")) {
        const std::string p = patch["preset"].is_string() ? patch["preset"].get<std::string>() : "";
        if (!known_preset(p)) throw std::runtime_error("unknown model preset");
        s.preset = p;
    }
    if (patch.contains("profiles")) {
        if (!patch["profiles"].is_object()) throw std::runtime_error("profiles must be an object");
        for (const auto & [name, j] : patch["profiles"].items()) {
            if (!known_preset(name)) throw std::runtime_error("unknown model preset " + name);
            if (!j.is_object()) throw std::runtime_error("a preset must be an object");
            Profile & p = name == "z-image-turbo" ? s.z_image_turbo : name == "custom" ? s.custom : s.flux2_klein_4b;
            auto str = [&](const char * k, std::string & v) {
                if (!j.contains(k)) return;
                if (!j[k].is_string()) throw std::runtime_error(std::string(k) + " must be a path");
                v = trim(j[k].get<std::string>());
            };
            str("diffusion", p.diffusion);
            str("vae", p.vae);
            str("textEncoder", p.text_encoder);
            if (j.contains("steps")) {
                if (!j["steps"].is_number() || j["steps"].get<double>() < 1 || j["steps"].get<double>() > 150)
                    throw std::runtime_error("steps must be from 1 to 150");
                p.steps = (int) std::lround(j["steps"].get<double>());
            }
            if (j.contains("cfg")) {
                if (!j["cfg"].is_number() || j["cfg"].get<double>() < 0 || j["cfg"].get<double>() > 30)
                    throw std::runtime_error("the CFG scale must be from 0 to 30");
                p.cfg = j["cfg"].get<double>();
            }
            auto dim = [&](const char * k, int & v) {
                if (!j.contains(k)) return;
                if (!j[k].is_number()) throw std::runtime_error(std::string(k) + " must be a number");
                const double d = j[k].get<double>();
                if (d < 64 || d > 2048 || std::fmod(d, 16) != 0)
                    throw std::runtime_error(std::string(k) + " must be from 64 to 2048, a multiple of 16");
                v = (int) d;
            };
            dim("width", p.width);
            dim("height", p.height);
            if (j.contains("offload")) {
                if (!j["offload"].is_boolean()) throw std::runtime_error("offload must be true or false");
                p.offload = j["offload"].get<bool>();
            }
        }
    }
    if (!write_file(fs::u8path(data_dir_) / kSettingsFile, settings_json(s).dump(2)))
        throw std::runtime_error("the image generation settings could not be saved");
    json out = settings_json(s);
    out["outputDir"] = output_dir();
    return out;
}

Result ImageGen::generate(const std::string & prompt_in, long long seed, const std::string & reference_path) {
    std::lock_guard<std::mutex> one(run_);
    Result r;
    const std::string prompt = trim(prompt_in);
    Settings s;
    {
        std::lock_guard<std::mutex> lk(m_);
        s = load_locked();
    }
    if (!s.enabled) {
        r.message = "Image generation is switched off (Settings > Image generation).";
        return r;
    }
    if (prompt.empty()) {
        r.message = "Describe the image to generate.";
        return r;
    }
    if (prompt.size() > kMaxPrompt) {
        r.message = "The image description is too long.";
        return r;
    }
    std::error_code ec;
    if (s.sd_cli.empty() || !fs::is_regular_file(fs::u8path(s.sd_cli), ec)) {
        r.message = "sd-cli.exe was not found: set its path in Settings > Image generation.";
        return r;
    }
    const Profile & p = s.active();
    if (p.diffusion.empty() || !fs::is_regular_file(fs::u8path(p.diffusion), ec)) {
        r.message = "The diffusion model file of the selected preset was not found: set it in Settings > Image generation.";
        return r;
    }
    for (const auto & [what, path] : {std::pair{"VAE", p.vae}, std::pair{"text encoder", p.text_encoder}}) {
        if (!path.empty() && !fs::is_regular_file(fs::u8path(path), ec)) {
            r.message = std::string("The ") + what + " file of the selected preset was not found: " + path;
            return r;
        }
    }

    const fs::path dir = fs::u8path(output_dir());
    fs::create_directories(dir, ec);
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
    std::random_device rd;
    char rnd[8];
    std::snprintf(rnd, sizeof rnd, "%04x", rd() & 0xffff);
    std::string name = std::string("img-") + stamp + "-" + rnd + ".png";
    for (int i = 1; fs::exists(dir / name, ec); ++i) name = std::string("img-") + stamp + "-" + rnd + "-" + std::to_string(i) + ".png";
    const std::string out = (dir / name).u8string();

    if (!reference_path.empty() && !fs::is_regular_file(fs::u8path(reference_path), ec)) {
        r.message = "The image to edit was not found.";
        return r;
    }

    const std::vector<std::string> args = command_line(s, prompt, out, seed, reference_path);
    std::vector<const char *> cmd;
    for (const auto & a : args) cmd.push_back(a.c_str());
    cmd.push_back(nullptr);
    const auto started = std::chrono::steady_clock::now();
    subprocess_s proc;
    const int opts = subprocess_option_combined_stdout_stderr | subprocess_option_inherit_environment |
                     subprocess_option_no_window;
    if (subprocess_create(cmd.data(), opts, &proc) != 0) {
        r.message = "sd-cli could not be started: " + s.sd_cli;
        return r;
    }
    std::string log;
    char buf[4096];
    unsigned got;
    while ((got = subprocess_read_stdout(&proc, buf, sizeof buf)) > 0) {
        log.append(buf, got);
        if (log.size() > 64 * 1024) log.erase(0, log.size() - 32 * 1024);
    }
    int code = -1;
    subprocess_join(&proc, &code);
    subprocess_destroy(&proc);
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    if (code != 0 || !fs::is_regular_file(dir / name, ec) || fs::file_size(dir / name, ec) == 0) {
        fs::remove(dir / name, ec);
        r.message = "sd-cli failed (exit code " + std::to_string(code) + "):\n" + tail(log, 1500);
        return r;
    }
    r.ok = true;
    r.file = name;
    return r;
}

namespace {

// A bare image file name in the output folder: letters, digits, dot, dash, underscore, ending in
// .png, .jpg, .jpeg or .webp; no folder, no "..".
bool reference_name(const std::string & n) {
    if (n.size() < 5 || n.size() > 120) return false;
    if (n.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != std::string::npos ||
        n.find("..") != std::string::npos)
        return false;
    std::string lower = n;
    for (char & c : lower) c = (char) std::tolower((unsigned char) c);
    for (const char * ext : {".png", ".jpg", ".jpeg", ".webp"}) {
        const size_t e = std::strlen(ext);
        if (lower.size() > e && lower.compare(lower.size() - e, e, ext) == 0) return true;
    }
    return false;
}

bool base64_decode(const std::string & in, std::string & out) {
    auto val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    out.clear();
    int buf = 0, bits = 0;
    for (unsigned char c : in) {
        if (c == '=' ) break;
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        const int v = val(c);
        if (v < 0) return false;
        buf = (buf << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += (char) ((buf >> bits) & 0xff);
        }
    }
    return true;
}

// What the bytes are, by their first bytes: png, jpg or webp; "" for anything else.
const char * image_kind(const std::string & b) {
    if (b.size() > 8 && (unsigned char) b[0] == 0x89 && b.compare(1, 3, "PNG") == 0) return "png";
    if (b.size() > 3 && (unsigned char) b[0] == 0xff && (unsigned char) b[1] == 0xd8) return "jpg";
    if (b.size() > 12 && b.compare(0, 4, "RIFF") == 0 && b.compare(8, 4, "WEBP") == 0) return "webp";
    return "";
}

constexpr size_t kMaxReferenceBytes = 16u << 20;

} // namespace

std::string ImageGen::reference(const json & b, std::string & temporary) const {
    temporary.clear();
    if (!b.is_object()) return "";
    const fs::path dir = fs::u8path(output_dir());
    std::error_code ec;
    if (b.contains("referenceImage") && !b["referenceImage"].is_null() &&
        !(b["referenceImage"].is_string() && b["referenceImage"].get<std::string>().empty())) {
        if (!b["referenceImage"].is_string()) throw std::runtime_error("referenceImage must be an image data URL");
        const std::string url = b["referenceImage"].get<std::string>();
        const size_t comma = url.find(',');
        if (url.compare(0, 11, "data:image/") != 0 || comma == std::string::npos ||
            url.substr(0, comma).find(";base64") == std::string::npos)
            throw std::runtime_error("The attached image could not be read.");
        std::string bytes;
        if (!base64_decode(url.substr(comma + 1), bytes) || bytes.empty())
            throw std::runtime_error("The attached image could not be read.");
        if (bytes.size() > kMaxReferenceBytes) throw std::runtime_error("The attached image is too large to edit.");
        const std::string kind = image_kind(bytes);
        if (kind.empty()) throw std::runtime_error("The attached file is not a PNG, JPEG or WebP image.");
        fs::create_directories(dir, ec);
        std::random_device rd;
        std::string name;
        do {
            char rnd[16];
            std::snprintf(rnd, sizeof rnd, "%08x", (unsigned) rd());
            name = std::string("edit-ref-") + rnd + "." + kind;
        } while (fs::exists(dir / name, ec));
        const fs::path p = dir / name;
        {
            std::ofstream out(p, std::ios::binary | std::ios::trunc);
            if (!out) throw std::runtime_error("The attached image could not be saved for editing.");
            out.write(bytes.data(), (std::streamsize) bytes.size());
            if (!out) {
                out.close();
                fs::remove(p, ec);
                throw std::runtime_error("The attached image could not be saved for editing.");
            }
        }
        temporary = p.u8string();
        return temporary;
    }
    if (b.contains("referenceFile") && !b["referenceFile"].is_null() &&
        !(b["referenceFile"].is_string() && b["referenceFile"].get<std::string>().empty())) {
        if (!b["referenceFile"].is_string() || !reference_name(b["referenceFile"].get<std::string>()))
            throw std::runtime_error("The image to edit is not one of the saved images.");
        const fs::path p = dir / b["referenceFile"].get<std::string>();
        if (!fs::is_regular_file(p, ec)) throw std::runtime_error("The image to edit was not found.");
        return p.u8string();
    }
    return "";
}

void ImageGen::remove_reference(const std::string & temporary) {
    if (temporary.empty()) return;
    std::error_code ec;
    fs::remove(fs::u8path(temporary), ec);
}

std::string ImageGen::read(const std::string & name) const {
    if (!safe_name(name)) return "";
    const std::string bytes = read_file(fs::u8path(output_dir()) / name);
    if (bytes.empty()) return "";
    return "data:image/png;base64," + base64(bytes);
}

json ImageGen::load_chat_locked() const {
    const json j = parse_json(read_file(fs::u8path(output_dir()) / kChatFile));
    return j.is_object() ? j : json::object();
}

void ImageGen::save_chat_locked(const json & all) const {
    write_file(fs::u8path(output_dir()) / kChatFile, all.dump(2));
}

json ImageGen::chat_images(const std::string & conversation) const {
    std::lock_guard<std::mutex> lk(m_);
    const json all = load_chat_locked();
    if (!all.contains(conversation) || !all[conversation].is_array()) return json::array();
    return all[conversation];
}

json ImageGen::add_chat_image(const std::string & conversation, const std::string & file, const std::string & prompt,
                              const std::string & after) {
    std::lock_guard<std::mutex> lk(m_);
    json all = load_chat_locked();
    if (!all.contains(conversation) || !all[conversation].is_array()) all[conversation] = json::array();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    json e{{"id", "imagine-" + std::to_string(ms) + "-" + std::to_string(all[conversation].size())},
           {"file", file},
           {"prompt", prompt},
           {"after", after}};
    all[conversation].push_back(e);
    save_chat_locked(all);
    return e;
}

} // namespace bmoe::desktop::images
