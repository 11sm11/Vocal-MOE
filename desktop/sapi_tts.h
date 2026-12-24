// Windows speech (SAPI 5) for the desktop app's spoken replies: the voices Windows itself lists
// (classic SAPI 5 voices, NeuVoice among them, and the SAPI 5 default voice), which WebView2's
// window.speechSynthesis does not see (it lists the OneCore voices only). Every SAPI call runs on
// one worker thread of its own, a COM single-threaded apartment, so the window's thread never waits
// on speech. Elsewhere (Linux, macOS) it is a stub that reports itself unavailable.
#pragma once

#include <nlohmann/json.hpp>

#include <string>

namespace bmoe::desktop::sapi {

using json = nlohmann::ordered_json;

// {available: true, voices: [{voiceURI, name, lang, isDefault}]} on Windows when SAPI starts;
// {available: false, voices: []} elsewhere.
json voices();

// Speaks text (plain text) with the voice whose token id is voice_uri, or the current SAPI 5
// default voice when it is empty; rate is the UI's 0.5..2.0 (1.0 normal). Stops what was speaking.
// {ok: true} once the speech has started, {ok: false, message} when it could not.
json speak(const std::string & text, const std::string & voice_uri, double rate);

// Stops the speech under way. {ok: true}.
json stop();

// {speaking: true|false}.
json status();

// Stops the worker thread (the app is closing).
void shutdown();

} // namespace bmoe::desktop::sapi
