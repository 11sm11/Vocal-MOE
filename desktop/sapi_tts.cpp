#include "sapi_tts.h"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sapi.h>
#include <winnls.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

namespace bmoe::desktop::sapi {

namespace {

std::wstring widen(const std::string & s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), nullptr, 0);
    std::wstring w((size_t) std::max(n, 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), &w[0], n);
    return w;
}

std::string narrow(const wchar_t * w) {
    if (!w || !*w) return "";
    const int len = (int) wcslen(w);
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
    std::string s((size_t) std::max(n, 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w, len, &s[0], n, nullptr, nullptr);
    return s;
}

bool same_id(const std::wstring & a, const std::wstring & b) {
    return !a.empty() && !b.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

// A COM string SAPI allocated, copied out and freed.
std::wstring take(LPWSTR p) {
    std::wstring w = p ? p : L"";
    if (p) CoTaskMemFree(p);
    return w;
}

// The voices category (SPCAT_VOICES), without sphelper.h.
ISpObjectTokenCategory * voice_category() {
    ISpObjectTokenCategory * cat = nullptr;
    if (FAILED(CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL, IID_ISpObjectTokenCategory,
                                (void **) &cat)))
        return nullptr;
    if (FAILED(cat->SetId(SPCAT_VOICES, FALSE))) {
        cat->Release();
        return nullptr;
    }
    return cat;
}

std::wstring default_voice_id() {
    ISpObjectTokenCategory * cat = voice_category();
    if (!cat) return L"";
    LPWSTR id = nullptr;
    const HRESULT hr = cat->GetDefaultTokenId(&id);
    cat->Release();
    return SUCCEEDED(hr) ? take(id) : L"";
}

// "409" or "409;809" (hex LCIDs) as "en-US"; "en-US" when it cannot be told.
std::string language_of(ISpObjectToken * tok) {
    ISpDataKey * attrs = nullptr;
    if (FAILED(tok->OpenKey(L"Attributes", &attrs)) || !attrs) return "en-US";
    LPWSTR v = nullptr;
    const HRESULT hr = attrs->GetStringValue(L"Language", &v);
    attrs->Release();
    std::wstring lang = SUCCEEDED(hr) ? take(v) : L"";
    const size_t semi = lang.find(L';');
    if (semi != std::wstring::npos) lang.resize(semi);
    if (lang.empty()) return "en-US";
    wchar_t * end = nullptr;
    const unsigned long lcid = wcstoul(lang.c_str(), &end, 16);
    if (end == lang.c_str() || lcid == 0) return "en-US";
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    if (LCIDToLocaleName((LCID) lcid, name, LOCALE_NAME_MAX_LENGTH, 0) <= 0 || !name[0]) return "en-US";
    return narrow(name);
}

std::wstring token_id(ISpObjectToken * tok) {
    LPWSTR id = nullptr;
    return SUCCEEDED(tok->GetId(&id)) ? take(id) : L"";
}

// The token with this id, bound by its own id; null when there is none.
ISpObjectToken * token_for(const std::wstring & id) {
    if (id.empty()) return nullptr;
    ISpObjectToken * tok = nullptr;
    if (FAILED(CoCreateInstance(CLSID_SpObjectToken, nullptr, CLSCTX_ALL, IID_ISpObjectToken, (void **) &tok)))
        return nullptr;
    if (FAILED(tok->SetId(nullptr, id.c_str(), FALSE))) {
        tok->Release();
        return nullptr;
    }
    return tok;
}

// The UI's rate, 0.5..2.0, as SAPI's -10..10 (0 normal).
long sapi_rate(double rate) {
    if (!std::isfinite(rate)) rate = 1.0;
    rate = std::min(2.0, std::max(0.5, rate));
    const long r = std::lround((rate - 1.0) * 10.0);
    return std::min(10L, std::max(-10L, r));
}

// The worker: one STA thread owning the voice.
class Worker {
public:
    ~Worker() { shutdown(); }

    json run(std::function<json(ISpVoice *&, bool &)> job) {
        std::future<json> f;
        {
            std::lock_guard<std::mutex> lk(m_);
            if (done_) return json{{"ok", false}, {"message", "the app is closing"}};
            if (!t_.joinable()) t_ = std::thread([this] { loop(); });
            auto p = std::make_shared<std::promise<json>>();
            f = p->get_future();
            q_.push_back([job = std::move(job), p, this] { p->set_value(job(voice_, ok_)); });
        }
        cv_.notify_one();
        return f.get();
    }

    void shutdown() {
        {
            std::lock_guard<std::mutex> lk(m_);
            done_ = true;
        }
        cv_.notify_one();
        if (t_.joinable()) t_.join();
    }

private:
    void loop() {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        for (;;) {
            std::function<void()> fn;
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [this] { return done_ || !q_.empty(); });
                if (q_.empty()) break; // done
                fn = std::move(q_.front());
                q_.pop_front();
            }
            fn();
        }
        if (voice_) {
            voice_->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
            voice_->Release();
            voice_ = nullptr;
        }
        if (SUCCEEDED(co)) CoUninitialize();
    }

    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> q_;
    std::thread t_;
    bool done_ = false;
    ISpVoice * voice_ = nullptr; // the worker's
    bool ok_ = false;            // the worker's: COM is up here
};

Worker & worker() {
    static Worker w;
    return w;
}

// Makes the voice on first use. Runs on the worker.
bool ensure_voice(ISpVoice *& voice) {
    if (voice) return true;
    return SUCCEEDED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, (void **) &voice)) && voice;
}

} // namespace

json voices() {
    return worker().run([](ISpVoice *& voice, bool &) -> json {
        (void) voice;
        json out{{"available", false}, {"voices", json::array()}};
        ISpObjectTokenCategory * cat = voice_category();
        if (!cat) return out;
        out["available"] = true;
        const std::wstring def = default_voice_id();
        IEnumSpObjectTokens * e = nullptr;
        if (SUCCEEDED(cat->EnumTokens(nullptr, nullptr, &e)) && e) {
            ISpObjectToken * tok = nullptr;
            while (e->Next(1, &tok, nullptr) == S_OK && tok) {
                const std::wstring id = token_id(tok);
                LPWSTR d = nullptr;
                std::wstring name = SUCCEEDED(tok->GetStringValue(nullptr, &d)) ? take(d) : L"";
                if (name.empty()) {
                    d = nullptr;
                    if (SUCCEEDED(tok->GetStringValue(L"Name", &d))) name = take(d);
                }
                if (!id.empty()) {
                    out["voices"].push_back(json{{"voiceURI", narrow(id.c_str())},
                                                 {"name", narrow((name.empty() ? id : name).c_str())},
                                                 {"lang", language_of(tok)},
                                                 {"isDefault", same_id(id, def)}});
                }
                tok->Release();
                tok = nullptr;
            }
            e->Release();
        }
        cat->Release();
        return out;
    });
}

json speak(const std::string & text, const std::string & voice_uri, double rate) {
    const std::wstring wtext = widen(text);
    const std::wstring wid = widen(voice_uri);
    return worker().run([wtext, wid, rate](ISpVoice *& voice, bool &) -> json {
        if (!ensure_voice(voice)) return json{{"ok", false}, {"message", "Windows speech (SAPI 5) is not available"}};
        voice->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
        // The chosen voice, or the SAPI 5 default as it is now, so a changed default is heard at once.
        const std::wstring want = wid.empty() ? default_voice_id() : wid;
        ISpObjectToken * tok = token_for(want);
        if (!tok && !wid.empty()) tok = token_for(default_voice_id());
        if (tok) {
            voice->SetVoice(tok);
            tok->Release();
        } else {
            voice->SetVoice(nullptr);
        }
        voice->SetRate(sapi_rate(rate));
        const HRESULT hr = voice->Speak(wtext.c_str(), SPF_ASYNC | SPF_IS_NOT_XML, nullptr);
        if (FAILED(hr)) return json{{"ok", false}, {"message", "Windows speech could not speak"}};
        return json{{"ok", true}};
    });
}

json stop() {
    return worker().run([](ISpVoice *& voice, bool &) -> json {
        if (voice) voice->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
        return json{{"ok", true}};
    });
}

json status() {
    return worker().run([](ISpVoice *& voice, bool &) -> json {
        bool speaking = false;
        if (voice) {
            SPVOICESTATUS st{};
            if (SUCCEEDED(voice->GetStatus(&st, nullptr))) speaking = st.dwRunningState == SPRS_IS_SPEAKING;
        }
        return json{{"speaking", speaking}};
    });
}

void shutdown() { worker().shutdown(); }

} // namespace bmoe::desktop::sapi

#else

namespace bmoe::desktop::sapi {

json voices() { return json{{"available", false}, {"voices", json::array()}}; }
json speak(const std::string &, const std::string &, double) {
    return json{{"ok", false}, {"message", "Windows speech is only in the Windows app"}};
}
json stop() { return json{{"ok", true}}; }
json status() { return json{{"speaking", false}}; }
void shutdown() {}

} // namespace bmoe::desktop::sapi

#endif
