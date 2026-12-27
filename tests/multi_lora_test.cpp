// Multiple LoRA adapters and saved model plans: parsing, persistence and per-model settings.
#include "bmoe/params.h"
#include "settings_store.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace bmoe;
using namespace bmoe::server;
namespace fs = std::filesystem;

static int failures = 0;
static void check(bool ok, const std::string & what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++failures;
}

static void flag(RunConfig & c, const std::string & name, const std::string & value) {
    const FlagResult r = apply_flag(c, name.c_str(), value.c_str());
    check(r.matched && r.error.empty(), name + " " + value + (r.error.empty() ? "" : ": " + r.error));
}

int main() {
    const std::string bs(1, char(92));
    const std::string win = "C:" + bs + "adapters" + bs + "first.gguf";
    std::vector<LoraEntry> list;
    std::string err;

    check(parse_lora_scaled(win + ":2.0,/tmp/second.gguf:-0.5,/tmp/third.gguf", list, err) && list.size() == 3 &&
              list[0].file == win && list[0].scale == 2.0f && list[1].scale == -0.5f &&
              list[2].file == "/tmp/third.gguf" && list[2].scale == 1.0f,
          "parses Windows and Unix paths, negative strengths and the default strength");
    check(parse_lora_scaled(win, list, err) && list.size() == 1 && list[0].file == win && list[0].scale == 1,
          "a Windows path without a strength defaults to 1");
    check(parse_lora_scaled("", list, err) && list.empty(), "an empty list is no adapters");
    check(parse_lora_scaled("/tmp/zero.gguf:0", list, err) && list.size() == 1 && list[0].scale == 0,
          "zero strength is accepted");

    const std::vector<LoraEntry> special = {{"/tmp/a,b.gguf", 1.5f}, {win, 0.25f}};
    check(parse_lora_scaled(format_lora_scaled(special), list, err) && list.size() == 2 &&
              list[0].file == special[0].file && list[0].scale == 1.5f && list[1].file == win,
          "paths with commas survive a round trip");

    for (const char * bad : {"/tmp/a.gguf:abc", "/tmp/a.gguf:", ":1", "/tmp/a.gguf:nan", "/tmp/a.gguf:inf",
                             "/tmp/a.gguf:11", "/tmp/a.gguf:-11", "/tmp/a.gguf:1,"}) {
        list = special;
        check(!parse_lora_scaled(bad, list, err) && list.size() == 2, std::string("rejects ") + bad);
    }

    RunConfig c;
    flag(c, "--lora", "/tmp/legacy.gguf");
    flag(c, "--lora-scale", "0.5");
    flag(c, "--lora-scaled", win + ":1.0");
    flag(c, "--lora-scaled", "/tmp/second.gguf:2.0");
    check(c.lora.entries().size() == 3 && c.lora.entries()[0].file == "/tmp/legacy.gguf" &&
              c.lora.entries()[0].scale == 0.5f && c.lora.entries()[2].scale == 2.0f,
          "repeated flags add adapters after the legacy single adapter");

    RunConfig back;
    const std::vector<std::string> args = to_args(c);
    for (size_t i = 0; i + 1 < args.size(); i += 2) flag(back, args[i], args[i + 1]);
    check(back.lora.entries().size() == 3 && format_lora_scaled(back.lora.entries()) == format_lora_scaled(c.lora.entries()),
          "the command line reproduces the adapters");
    flag(c, "--lora-scaled", "");
    check(c.lora.scaled.empty() && c.lora.file == "/tmp/legacy.gguf", "an empty flag clears the additional adapters");

    const fs::path dir = fs::temp_directory_path() / "bmoe-multi-lora-test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string path = (dir / "settings.json").u8string();
    const std::string a = (dir / "a.gguf").u8string();
    const std::string b = (dir / "b.gguf").u8string();

    {
        std::ofstream f(path);
        f << json{{"version", 1},
                  {"values", {{"model", a}, {"lora", "/tmp/legacy.gguf"}, {"lora-scale", 0.75}}}}.dump();
    }
    {
        SettingsStore s(RunConfig{}, path);
        check(s.load().empty(), "loads an existing single-adapter settings file");
        check(s.config().lora.file == "/tmp/legacy.gguf" && s.config().lora.scale == 0.75f,
              "existing single-adapter settings keep working");

        json rejected = s.apply(json{{"lora", ""},
                                     {"lora-scaled", json::array({{{"path", win}, {"scale", 1.0}},
                                                                  {{"path", "/tmp/second.gguf"}, {"scale", 2.0}},
                                                                  {{"path", "/tmp/third.gguf"}}})},
                                     {"ctx-size", 4096},
                                     {"temp", 0.7},
                                     {"top-p", 0.8},
                                     {"top-k", 30},
                                     {"repeat-penalty", 1.1},
                                     {"n-predict", 77},
                                     {"think", false},
                                     {"cache-type-k", "f16"}},
                                {});
        check(rejected.empty(), "accepts a list of adapters through settings");
        check(s.config().lora.entries().size() == 3 && s.config().lora.scaled[2].scale == 1.0f,
              "settings keep every adapter and its strength");

        rejected = s.apply(json{{"lora-scaled", json::array({{{"path", "/tmp/bad.gguf"}, {"scale", "bad"}}})}}, {});
        check(rejected.contains("lora-scaled") && s.config().lora.entries().size() == 3,
              "rejects an invalid adapter list without changing the settings");

        check(s.save_plan("First", s.config(), false).empty(), "saves the first plan");
        check(!s.save_plan("First", s.config(), false).empty(), "does not overwrite a plan unless asked");

        s.apply(json{{"model", b}}, {});
        check(!s.config().lora.enabled(), "another model without a plan has no adapters");
        s.apply(json{{"ctx-size", 1024}, {"temp", 0.2}}, {});
        check(s.save_plan("Second", s.config(), false).empty(), "saves a second plan without adapters");
    }
    {
        SettingsStore s(RunConfig{}, path);
        check(s.load().empty(), "reloads saved plans");
        check(s.config().model_path == b && !s.config().lora.enabled() && s.config().n_ctx == 1024,
              "the selected plan is restored after a restart");
        s.apply(json{{"model", a}}, {});
        RunConfig x = s.config();
        check(x.lora.entries().size() == 3 && x.lora.entries()[1].scale == 2.0f && x.n_ctx == 4096 &&
                  x.sampling.temp == 0.7f,
              "switching models restores adapters, context and sampling");
        check(find_param("top-p")->get(x) == "0.8" && find_param("top-k")->get(x) == "30" &&
                  find_param("n-predict")->get(x) == "77" && find_param("cache-type-k")->get(x) == "f16",
              "restores the other saved model settings");

        s.apply_plan({{"ctx-size", "8192"}}, json::array(), a);
        check(s.config().n_ctx == 4096 && s.config_with_plan({{"ctx-size", "8192"}}).n_ctx == 4096,
              "a saved plan takes precedence over an automatic plan");

        s.apply(json{{"temp", 0.9}}, {});
        check(s.config().sampling.temp == 0.9f, "a setting can be changed while a saved plan is in use");
        check(s.save_plan("First", s.config(), true).empty(), "overwrites a saved plan");

        check(s.select_saved_plan(a, "").empty() && !s.config().lora.enabled(), "None clears the model's adapters");
        check(s.select_saved_plan(b, "First").empty(), "assigns a saved plan to another model");
        s.apply(json{{"model", b}}, {});
        check(s.config().model_path == b && s.config().lora.entries().size() == 3 &&
                  s.config().sampling.temp == 0.9f,
              "a plan used by another model keeps that model and restores the overwritten values");

        check(s.delete_saved_plan("First").empty() && !s.has_saved_plan() && !s.config().lora.enabled(),
              "deleting a plan removes its assignments");
        check(s.delete_saved_plan("Second").empty(), "deletes the remaining plan");
        check(s.config().lora.entries().size() == 3, "without saved plans the earlier global settings return");
    }
    fs::remove_all(dir);
    return failures ? 1 : 0;
}
