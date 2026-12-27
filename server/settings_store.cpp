#include "settings_store.h"
#include "param_keys.h"

#include "atomic_file.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <cmath>
#include <utility>

namespace fs = std::filesystem;

namespace bmoe::server {

namespace {

bool saved_plan_param(const ParamDesc & d) {
    // The model is the one being loaded. A file the engine writes is set at launch only.
    if (d.key == param_key::model) return false;
    return d.type != ParamType::Path || d.companion != CompanionKind::None;
}

std::string model_key(const std::string & path) {
    if (path.empty()) return path;
    return fs::u8path(path).lexically_normal().generic_u8string();
}

bool lora_key(const std::string & k) {
    return k == "lora" || k == "lora-scale" || k == "lora-scaled";
}

} // namespace


SettingsStore::SettingsStore(RunConfig defaults, std::string path)
    : defaults_(std::move(defaults)), path_(std::move(path)) {}

std::vector<std::string> SettingsStore::load() {
    std::vector<std::string> warnings;
    std::ifstream in(fs::u8path(path_));
    if (!in) return warnings; // first start
    json doc;
    try {
        in >> doc;
    } catch (const std::exception & e) {
        warnings.push_back("settings file " + path_ + " is not valid JSON (" + e.what() + "); starting from defaults");
        return warnings;
    }
    const json values = doc.value("values", json::object());
    std::lock_guard<std::mutex> lk(m_);
    if (doc.contains("auto_plan") && doc["auto_plan"].is_boolean()) {
        auto_plan_set_ = true;
        auto_plan_ = doc["auto_plan"].get<bool>();
    }
    if (doc.contains("model_folders")) {
        const json & f = doc["model_folders"];
        if (!f.is_object()) {
            warnings.push_back("dropping saved model folders: not an object");
        } else {
            if (f.contains("models_dir") && f["models_dir"].is_string())
                folders_.models_dir = f["models_dir"].get<std::string>();
            if (f.contains("scan_dirs") && f["scan_dirs"].is_array())
                for (const json & d : f["scan_dirs"])
                    if (d.is_string()) folders_.scan_dirs.push_back(d.get<std::string>());
        }
    }
    if (doc.contains("recent_models") && doc["recent_models"].is_array())
        for (const json & r : doc["recent_models"])
            if (r.is_string() && recent_.size() < k_recent_models) recent_.push_back(r.get<std::string>());
    if (doc.contains("saved_plans") && doc["saved_plans"].is_object()) {
        for (auto p = doc["saved_plans"].begin(); p != doc["saved_plans"].end(); ++p) {
            if (!p.value().is_object() || !p.value().contains("values") || !(*p)["values"].is_object()) {
                warnings.push_back("dropping saved plan '" + p.key() + "': not a plan");
                continue;
            }
            json kept = json::object();
            for (auto v = (*p)["values"].begin(); v != (*p)["values"].end(); ++v) {
                const ParamDesc * d = find_param(v.key());
                std::string s, err;
                RunConfig scratch;
                if (!d || !saved_plan_param(*d) || !value_to_param_string(v.value(), s) || !d->set(scratch, s, err)) {
                    warnings.push_back("dropping saved plan '" + p.key() + "' setting '" + v.key() + "'");
                    continue;
                }
                kept[v.key()] = s;
            }
            saved_plans_[p.key()] = {{"values", kept}};
        }
    }
    if (doc.contains("model_plans") && doc["model_plans"].is_object()) {
        for (auto m = doc["model_plans"].begin(); m != doc["model_plans"].end(); ++m) {
            if (m.value().is_string() && saved_plans_.contains(m.value().get<std::string>()))
                model_plans_[model_key(m.key())] = m.value();
        }
    }
    for (auto it = values.begin(); it != values.end(); ++it) {
        const ParamDesc * d = find_param(it.key());
        std::string s, err;
        RunConfig scratch;
        if (!d) {
            warnings.push_back("dropping saved setting '" + it.key() + "': this build has no such parameter");
        } else if (!value_to_param_string(it.value(), s) || !d->set(scratch, s, err)) {
            warnings.push_back("dropping saved setting '" + it.key() + "': " + (err.empty() ? "wrong type" : err));
        } else {
            user_[it.key()] = s;
        }
    }
    return warnings;
}

void SettingsStore::set_launch_values(std::map<std::string, std::string> values) {
    std::lock_guard<std::mutex> lk(m_);
    launch_ = std::move(values);
}

json SettingsStore::apply(const json & input, const std::vector<std::string> & reset) {
    json rejected = json::object();
    std::lock_guard<std::mutex> lk(m_);
    json values = input;

    // The API may name the adapters as a list of {path, scale}; the table keeps them as one string.
    if (values.contains("lora-scaled") && values["lora-scaled"].is_array()) {
        std::vector<LoraEntry> list;
        std::string err;
        for (const json & e : values["lora-scaled"]) {
            if (!e.is_object() || !e.contains("path") || !e["path"].is_string() ||
                e["path"].get<std::string>().empty() ||
                (e.contains("scale") && !e["scale"].is_number())) {
                err = "expects a list of {path, scale}";
                break;
            }
            const double scale = e.contains("scale") ? e["scale"].get<double>() : 1.0;
            if (!std::isfinite(scale) || scale < LoraConfig::scale_min || scale > LoraConfig::scale_max) {
                err = "strength must be between -10 and 10";
                break;
            }
            list.push_back({e["path"].get<std::string>(), (float) scale});
        }
        if (err.empty()) {
            values["lora-scaled"] = format_lora_scaled(list);
        } else {
            rejected["lora-scaled"] = err;
            values.erase("lora-scaled");
        }
    }

    const std::string before = operator_config_locked().model_path;
    if (edits_model_ != before) {
        edits_.clear();
        edits_model_ = before;
    }

    // Change the model first: the other values of the same request belong to the model it names.
    auto change_model = [&]() {
        const std::string now = operator_config_locked().model_path;
        if (now != edits_model_) {
            edits_.clear();
            edits_model_ = now;
        }
    };

    const bool scoped = !saved_plans_.empty();
    const auto per_model = [&](const ParamDesc * d) {
        return scoped && d && saved_plan_param(*d) && !operator_config_locked().model_path.empty();
    };

    for (const std::string & k : reset) {
        const ParamDesc * d = find_param(k);
        if (per_model(d)) {
            const json * plan = saved_plan_locked(edits_model_);
            if (plan && (*plan)["values"].contains(k)) {
                edits_[k] = (*plan)["values"][k].get<std::string>();
            } else if (!plan && lora_key(k)) {
                edits_[k] = d->get(defaults_);
            } else {
                user_.erase(k);
                launch_.erase(k);
                edits_.erase(k);
            }
            continue;
        }
        user_.erase(k);
        launch_.erase(k);
    }
    change_model();

    std::vector<std::string> order;
    if (values.contains(param_key::model)) order.push_back(param_key::model);
    for (auto it = values.begin(); it != values.end(); ++it)
        if (it.key() != param_key::model) order.push_back(it.key());

    for (const std::string & k : order) {
        const ParamDesc * d = find_param(k);
        if (!d) {
            rejected[k] = "no such parameter";
            continue;
        }
        std::string s, err;
        RunConfig scratch;
        if (!value_to_param_string(values[k], s)) {
            rejected[k] = "expects a boolean, a number or a string";
            continue;
        }
        if (!d->set(scratch, s, err)) {
            rejected[k] = err;
            continue;
        }
        if (per_model(d)) {
            edits_[k] = s;
            continue;
        }
        user_[k] = s;
        launch_.erase(k);
        if (k == param_key::model) change_model();
    }
    save_locked();
    return rejected;
}

bool SettingsStore::forget_missing_model(const std::function<bool(const std::string &)> & exists) {
    std::lock_guard<std::mutex> lk(m_);
    if (launch_.count(param_key::model)) return false;
    const auto it = user_.find(param_key::model);
    // dt:srv.forget-missing
    if (it == user_.end() || it->second.empty() || exists(it->second)) return false;
    user_.erase(it);
    save_locked();
    return true;
}

void SettingsStore::apply_plan(std::map<std::string, std::string> values, json decisions, std::string model) {
    std::lock_guard<std::mutex> lk(m_);
    plan_ = std::move(values);
    decisions_ = std::move(decisions);
    plan_model_ = std::move(model);
}

void SettingsStore::clear_plan() {
    std::lock_guard<std::mutex> lk(m_);
    plan_.clear();
    decisions_ = nullptr;
    plan_model_.clear();
}

RunConfig SettingsStore::config_with_plan(const std::map<std::string, std::string> & values) const {
    std::lock_guard<std::mutex> lk(m_);
    RunConfig c = defaults_;
    std::string err;
    for (const auto * layer : {&values, &user_, &launch_})
        for (const auto & kv : *layer)
            if (const ParamDesc * d = find_param(kv.first)) d->set(c, kv.second, err);
    overlay_saved_locked(c);
    return c;
}

RunConfig SettingsStore::operator_config_locked() const {
    RunConfig c = defaults_;
    std::string err;
    for (const auto * layer : {&user_, &launch_})
        for (const auto & kv : *layer)
            if (const ParamDesc * d = find_param(kv.first)) d->set(c, kv.second, err);
    return c;
}

bool SettingsStore::plan_in_force_locked(const RunConfig & operator_config) const {
    return !plan_.empty() && operator_config.model_path == plan_model_;
}

const json * SettingsStore::saved_plan_locked(const std::string & model) const {
    const auto m = model_plans_.find(model_key(model));
    if (m == model_plans_.end() || !m->is_string()) return nullptr;
    const auto p = saved_plans_.find(m->get<std::string>());
    return p == saved_plans_.end() ? nullptr : &(*p);
}

void SettingsStore::overlay_saved_locked(RunConfig & c) const {
    if (saved_plans_.empty() || c.model_path.empty()) return;
    std::string err;
    const auto put = [&](const std::string & k, const std::string & v) {
        const ParamDesc * d = find_param(k);
        if (d && saved_plan_param(*d)) d->set(c, v, err);
    };
    if (const json * plan = saved_plan_locked(c.model_path)) {
        const json & values = (*plan)["values"];
        for (const ParamDesc & d : params()) {
            const auto v = values.find(d.key);
            if (v != values.end() && v->is_string()) put(d.key, v->get<std::string>());
        }
    } else {
        // None: this model starts without LoRA adapters, whatever another model or the earlier
        // global settings used.
        c.lora = LoraConfig{};
    }
    if (edits_model_ == c.model_path)
        for (const ParamDesc & d : params()) {
            const auto e = edits_.find(d.key);
            if (e != edits_.end()) put(d.key, e->second);
        }
}

RunConfig SettingsStore::build_locked() const {
    RunConfig c = operator_config_locked();
    // dt:srv.layers
    if (plan_in_force_locked(c)) {
        c = defaults_;
        std::string err;
        for (const auto * layer : {&plan_, &user_, &launch_})
            for (const auto & kv : *layer)
                if (const ParamDesc * d = find_param(kv.first)) d->set(c, kv.second, err);
    }
    overlay_saved_locked(c);
    return c;
}

RunConfig SettingsStore::config() const {
    std::lock_guard<std::mutex> lk(m_);
    return build_locked();
}

RunConfig SettingsStore::planning_config() const {
    std::lock_guard<std::mutex> lk(m_);
    RunConfig c = operator_config_locked();
    overlay_saved_locked(c);
    return c;
}

RunConfig SettingsStore::api_config() const {
    std::lock_guard<std::mutex> lk(m_);
    RunConfig c = build_locked();
    // dt:srv.api-think
    const json * saved = saved_plan_locked(c.model_path);
    const bool saved_think = saved && (*saved)["values"].contains("think");
    const bool edited_think = edits_model_ == c.model_path && edits_.count("think");
    if (!launch_.count("think") && !user_.count("think") && !saved_think && !edited_think) c.think = true;
    return c;
}

std::vector<std::string> SettingsStore::operator_keys() const {
    std::lock_guard<std::mutex> lk(m_);
    std::set<std::string> keys;
    for (const auto & kv : launch_)
        keys.insert(kv.first);
    for (const auto & kv : user_)
        keys.insert(kv.first);
    const std::string model = operator_config_locked().model_path;
    if (const json * plan = saved_plan_locked(model))
        for (auto it = (*plan)["values"].begin(); it != (*plan)["values"].end(); ++it)
            keys.insert(it.key());
    if (!saved_plans_.empty() && edits_model_ == model)
        for (const auto & kv : edits_)
            keys.insert(kv.first);
    return {keys.begin(), keys.end()};
}

std::vector<std::string> SettingsStore::launch_keys() const {
    std::lock_guard<std::mutex> lk(m_);
    std::vector<std::string> keys;
    for (const auto & kv : launch_)
        keys.push_back(kv.first);
    return keys;
}

bool SettingsStore::auto_plan(bool fallback) const {
    std::lock_guard<std::mutex> lk(m_);
    if (launch_auto_plan_set_) return launch_auto_plan_;
    return auto_plan_set_ ? auto_plan_ : fallback;
}

void SettingsStore::set_auto_plan(bool on) {
    std::lock_guard<std::mutex> lk(m_);
    auto_plan_set_ = true;
    auto_plan_ = on;
    launch_auto_plan_set_ = false;
    save_locked();
}

void SettingsStore::set_launch_auto_plan(bool on) {
    std::lock_guard<std::mutex> lk(m_);
    launch_auto_plan_set_ = true;
    launch_auto_plan_ = on;
}

SettingsStore::ModelFolders SettingsStore::model_folders() const {
    std::lock_guard<std::mutex> lk(m_);
    return folders_;
}

void SettingsStore::set_model_folders(ModelFolders f) {
    std::lock_guard<std::mutex> lk(m_);
    folders_ = std::move(f);
    save_locked();
}

std::vector<std::string> SettingsStore::recent_models() const {
    std::lock_guard<std::mutex> lk(m_);
    return recent_;
}

void SettingsStore::note_loaded(const std::string & model_path) {
    if (model_path.empty()) return;
    std::lock_guard<std::mutex> lk(m_);
    if (!recent_.empty() && recent_.front() == model_path) return; // a reload writes nothing
    recent_.erase(std::remove(recent_.begin(), recent_.end(), model_path), recent_.end());
    recent_.insert(recent_.begin(), model_path);
    if (recent_.size() > k_recent_models) recent_.resize(k_recent_models);
    save_locked();
}

json SettingsStore::plan_decisions() const {
    std::lock_guard<std::mutex> lk(m_);
    return plan_in_force_locked(operator_config_locked()) ? decisions_ : json(nullptr);
}

json SettingsStore::saved_plans() const {
    std::lock_guard<std::mutex> lk(m_);
    json names = json::array();
    for (auto it = saved_plans_.begin(); it != saved_plans_.end(); ++it) names.push_back(it.key());
    return {{"plans", names}, {"models", model_plans_}};
}

bool SettingsStore::has_saved_plan() const {
    std::lock_guard<std::mutex> lk(m_);
    return saved_plan_locked(operator_config_locked().model_path) != nullptr;
}

RunConfig SettingsStore::snapshot_for_save(const std::map<std::string, std::string> * measured) const {
    std::lock_guard<std::mutex> lk(m_);
    if (!measured || saved_plan_locked(operator_config_locked().model_path)) return build_locked();
    RunConfig c = defaults_;
    std::string err;
    for (const auto * layer : {measured, &user_, &launch_})
        for (const auto & kv : *layer)
            if (const ParamDesc * d = find_param(kv.first)) d->set(c, kv.second, err);
    overlay_saved_locked(c);
    return c;
}

std::string SettingsStore::save_plan(const std::string & name, const RunConfig & cfg, bool overwrite) {
    std::lock_guard<std::mutex> lk(m_);
    if (name.empty()) return "a saved plan needs a name";
    const std::string model = operator_config_locked().model_path;
    if (model.empty() || cfg.model_path != model) return "choose a model before saving a plan";
    if (saved_plans_.contains(name) && !overwrite) return "a saved plan with this name already exists";

    json values = json::object();
    RunConfig normalized = cfg;
    normalized.lora.scaled = cfg.lora.entries();
    normalized.lora.file.clear();
    normalized.lora.scale = 1.0f;
    for (const ParamDesc & d : params())
        if (saved_plan_param(d)) values[d.key] = d.get(normalized);

    const json old_plans = saved_plans_, old_models = model_plans_;
    saved_plans_[name] = {{"values", values}};
    model_plans_[model_key(model)] = name;

    // The saved plan is the record of this setup. Report a failed write instead of claiming it saved.
    std::string err;
    if (!persist_locked(err)) {
        saved_plans_ = old_plans;
        model_plans_ = old_models;
        return "could not save the plan: " + err;
    }
    edits_.clear();
    edits_model_ = model;
    return "";
}

std::string SettingsStore::delete_saved_plan(const std::string & name) {
    std::lock_guard<std::mutex> lk(m_);
    if (!saved_plans_.contains(name)) return "no saved plan named " + name;
    const json old_plans = saved_plans_, old_models = model_plans_;
    saved_plans_.erase(name);
    for (auto it = model_plans_.begin(); it != model_plans_.end();) {
        if (it.value() == name) it = model_plans_.erase(it);
        else ++it;
    }
    std::string err;
    if (!persist_locked(err)) {
        saved_plans_ = old_plans;
        model_plans_ = old_models;
        return "could not delete the plan: " + err;
    }
    edits_.clear();
    return "";
}

std::string SettingsStore::select_saved_plan(const std::string & model, const std::string & name) {
    std::lock_guard<std::mutex> lk(m_);
    if (model.empty()) return "model must be a path";
    if (!name.empty() && !saved_plans_.contains(name)) return "no saved plan named " + name;
    const json old_models = model_plans_;
    if (name.empty()) model_plans_.erase(model_key(model));
    else model_plans_[model_key(model)] = name;
    std::string err;
    if (!persist_locked(err)) {
        model_plans_ = old_models;
        return "could not save the selected plan: " + err;
    }
    if (model_key(operator_config_locked().model_path) == model_key(model)) edits_.clear();
    return "";
}

void SettingsStore::apply_wizard_to_saved(const std::map<std::string, std::string> & values) {
    std::lock_guard<std::mutex> lk(m_);
    const std::string model = operator_config_locked().model_path;
    if (saved_plans_.empty() || model.empty()) return;
    if (edits_model_ != model) {
        edits_.clear();
        edits_model_ = model;
    }
    // As with Apply itself, what the person set stays; the wizard changes the rest.
    for (const auto & kv : values) {
        const ParamDesc * d = find_param(kv.first);
        if (!d || !saved_plan_param(*d)) continue;
        if (user_.count(kv.first) || launch_.count(kv.first) || edits_.count(kv.first)) continue;
        edits_[kv.first] = kv.second;
    }
}

bool SettingsStore::persist_locked(std::string & err) const {
    json values = json::object();
    for (const auto & kv : user_)
        if (const ParamDesc * d = find_param(kv.first)) values[kv.first] = param_string_to_value(*d, kv.second);
    json doc = {{"version", 1}, {"values", values}};
    if (auto_plan_set_) doc["auto_plan"] = auto_plan_;
    if (!folders_.models_dir.empty() || !folders_.scan_dirs.empty())
        doc["model_folders"] = {{"models_dir", folders_.models_dir}, {"scan_dirs", folders_.scan_dirs}};
    if (!recent_.empty()) doc["recent_models"] = recent_;
    if (!saved_plans_.empty()) {
        doc["saved_plans"] = saved_plans_;
        doc["model_plans"] = model_plans_;
    }

    return write_file_atomic(path_, doc.dump(2) + "\n", false, err);
}

void SettingsStore::save_locked() const {
    // Best effort, like every save here: a file that cannot be written keeps the previous one.
    std::string err;
    persist_locked(err);
}

} // namespace bmoe::server
