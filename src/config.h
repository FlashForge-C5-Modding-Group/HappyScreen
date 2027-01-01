#pragma once
#include "config_override.h"
#include "hv/json.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <fstream>
#include <sstream>
#include <cctype>
#include <algorithm>
#include <type_traits>

class Config {
public:
    using json = nlohmann::json;

    static Config* get_instance() { static Config inst; return &inst; }

    bool load(const std::string& ini_path) {
        path_ = ini_path;
        override_path_.clear();
        j_ = json::object();
        return load_ini(ini_path, j_);
    }

    bool load_override(const std::string& ini_path) {
        override_path_ = ini_path;
        json override_json = json::object();
        if (!load_ini(ini_path, override_json)) {
            return false;
        }
        merge_override(j_, override_json);
        // Settings saved from the screen count even when the main config was
        // written before they existed.
        for (const char* key : SAVED_KEYS) {
            const auto saved = json::json_pointer(key);
            if (override_json.contains(saved)) {
                j_[saved] = override_json[saved];
            }
        }
        // the printers, as many as there are
        const auto moonraker = override_json.find("moonraker");
        if (moonraker != override_json.end() && moonraker->is_object()) {
            for (const auto& [key, value] : moonraker->items()) {
                if (key.rfind("host_", 0) == 0 || key.rfind("port_", 0) == 0) {
                    j_["moonraker"][key] = value;
                }
            }
        }
        return true;
    }

    // More sections, at the end of the file. Used even if that fails.
    bool append(const std::string& text) {
        std::istringstream in(text);
        read_ini(in, j_);
        std::ofstream file(path_, std::ios::app);
        file << text;
        file.close();
        return !file.fail();
    }

    void set_override_path(const std::string& ini_path) { override_path_ = ini_path; }
    // Only while this runs, never written to a file.
    void set_session(const std::string& section, const std::string& key, const json& value) { j_[section][key] = value; }
    void drop_section(const std::string& section) { j_.erase(section); }
    bool has_override_path() const { return !override_path_.empty(); }

    bool set_prompt_emergency_stop(bool enabled) {
        if (!ConfigOverride(writable_path()).set_prompt_emergency_stop(enabled)) {
            return false;
        }
        j_["ui"]["prompt_emergency_stop"] = enabled;
        return true;
    }

    bool set_display_sleep_sec(int32_t seconds) {
        if (seconds < -1 || !ConfigOverride(writable_path()).set_display_sleep_sec(seconds)) {
            return false;
        }
        j_["ui"]["display_sleep_sec"] = seconds;
        return true;
    }

    // One of the /ui/ entries of SAVED_KEYS.
    bool set_ui(const std::string& key, const std::string& value) {
        if (!ConfigOverride(writable_path()).set_ui(key, value)) {
            return false;
        }
        set_typed(j_["ui"], key, value);
        return true;
    }

    // The printers this screen can show: the first is [moonraker] host and port,
    // the next host_2 and port_2, then host_3 and port_3 and so on. "use" is the
    // one it connects to.
    struct Printer {
        std::string host;  // empty when it is not set
        uint32_t port;
    };
    Printer printer(int number) const {
        const std::string suffix = printer_suffix(number);
        return {get<std::string>("/moonraker/host" + suffix), get<uint32_t>("/moonraker/port" + suffix, 7125)};
    }
    // The first, and the others that are set. One that is removed leaves its
    // number free, so that the rest keep theirs.
    std::vector<int> printers() const {
        std::vector<int> numbers;
        const json* moonraker = find("/moonraker");
        if (moonraker != nullptr && moonraker->is_object()) {
            for (const auto& [key, value] : moonraker->items()) {
                long long number;
                if (key.rfind("host_", 0) == 0 && parse_int(key.substr(5), number) && number > 1 &&
                    number <= INT32_MAX && !printer(static_cast<int>(number)).host.empty()) {
                    numbers.push_back(static_cast<int>(number));
                }
            }
        }
        numbers.push_back(1);
        std::sort(numbers.begin(), numbers.end());
        return numbers;
    }
    int free_printer() const {
        int number = 2;
        while (!printer(number).host.empty()) {
            number++;
        }
        return number;
    }
    int printer_in_use() const {
        const int32_t number = get<int32_t>("/moonraker/use", 1);
        return number > 1 && !printer(number).host.empty() ? number : 1;
    }
    bool set_printer(int number, const Printer& printer) {
        const std::string suffix = printer_suffix(number);
        const ConfigOverride file(writable_path());
        if (!file.set_moonraker("host" + suffix, printer.host) ||
            !file.set_moonraker("port" + suffix, std::to_string(printer.port))) {
            return false;
        }
        j_["moonraker"]["host" + suffix] = printer.host;
        j_["moonraker"]["port" + suffix] = printer.port;
        return true;
    }
    bool use_printer(int number) {
        if (!ConfigOverride(writable_path()).set_moonraker("use", std::to_string(number))) {
            return false;
        }
        j_["moonraker"]["use"] = number;
        return true;
    }

    bool set_default_macro(const std::string& key, const std::string& value) {
        if (!ConfigOverride(writable_path()).set_default_macro(key, value)) {
            return false;
        }
        j_["default_macros"][key] = value;
        return true;
    }

    bool set_theme(const std::string& key, const std::string& value) {
        if (!ConfigOverride(writable_path()).set_theme(key, value)) {
            return false;
        }
        j_["theme"][key] = value;
        return true;
    }

#ifndef COSMOS
    bool set_language(const std::string& code) {
        if (!ConfigOverride(writable_path()).set_language(code)) {
          return false;
        }
        j_["ui"]["language"] = code;
        return true;
    }
#endif

    template <typename T>
    T get(const std::string& json_ptr, T def = T{}) const {
        const json* found = find(json_ptr);
        if (found == nullptr) {
            return def;
        }
        const json& v = *found;
        if constexpr (std::is_same_v<T, std::string>) {
            return v.is_string() ? v.get<std::string>() : def;
        }
        else if constexpr (std::is_same_v<T, bool>) {
            return v.is_boolean() ? v.get<bool>() : def;
        }
        else if constexpr (std::is_integral_v<T>) {
            if (v.is_number_integer()) {
                return static_cast<T>(v.get<long long>());
            }
            // The INI parser accepts 0 and 1 as boolean literals. Allow an
            // integral setting such as ui.display_rotate to use those values.
            if (v.is_boolean()) {
                return static_cast<T>(v.get<bool>());
            }
            return def;
        }
        else {
            static_assert(!sizeof(T*), "unsupported T");
        }
    }

    std::vector<json> get_objects(const std::string& json_ptr) const {
        std::vector<json> out;
        const auto jp = json::json_pointer(json_ptr);
        if (!j_.contains(jp)) {
            return out;
        }
        const json& a = j_.at(jp);
        if (!a.is_array()) {
            return out;
        }
        out.reserve(a.size());
        for (const auto& el : a) {
            if (el.is_object()) {
                out.push_back(el);
            }
        }
        return out;
    }

    const std::string& get_path() const { return path_; }

private:
    static constexpr const char* SAVED_KEYS[] = {
        "/ui/language", "/ui/web_language", "/ui/home_pages", "/ui/home_pages_tall", "/ui/sidebar",
        "/ui/macros", "/ui/calibrations", "/ui/tile_colours", "/ui/first_setup", "/ui/clock_utc_offset_min", "/ui/clock_24h", "/ui/console_times", "/ui/show_ip", "/ui/show_print_complete", "/ui/wake_on_print",
        "/ui/light_off_sec", "/ui/screensaver_sec", "/ui/screensaver_print", "/ui/screensaver_stays",
        "/ui/screensaver_style", "/ui/background", "/ui/background_pause", "/ui/gradients", "/ui/gpu", "/ui/keep_screen_on", "/ui/snake_best", "/ui/stack_best", "/ui/easter_eggs",
        "/ui/plugins_on", "/ui/recent_filaments", "/ui/cleared_print", "/ui/files_by_name", "/ui/preheat_presets",
        "/theme/mode", "/moonraker/use", "/ui/move_area"};

    static std::string printer_suffix(int number) { return number > 1 ? "_" + std::to_string(number) : ""; }

    // Some are asked for with every update: this follows "/ui/language" without
    // the strings a json_pointer makes of it.
    const json* find(std::string_view path) const {
        const json* at = &j_;
        while (!path.empty()) {
            path.remove_prefix(1);
            const auto key = path.substr(0, path.find('/'));
            const auto it = at->find(key);
            if (it == at->end()) {
                return nullptr;
            }
            at = &*it;
            path.remove_prefix(key.size());
        }
        return at;
    }

    Config() = default;
    Config(const Config&) = delete;
    Config& operator=(const Config&) = delete;

    // A configured override is the preferred place for UI-managed values.
    // Otherwise, persist them in the main config that was loaded at startup.
    const std::string& writable_path() const {
        return override_path_.empty() ? path_ : override_path_;
    }

    static void trim(std::string& s) {
        size_t b = 0; while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) {
            ++b;
        }
        size_t e = s.size(); while (e > b && std::isspace(static_cast<unsigned char>(s[e-1]))) {
            --e;
        }
        s.assign(s.data()+b, e-b);
    }
    static std::string unquote(std::string s) {
        if (s.size() >= 2 && ((s.front()=='"' && s.back()=='"') || (s.front()=='\'' && s.back()=='\''))) {
            return s.substr(1, s.size()-2);
        }
        return s;
    }
    static bool parse_bool(const std::string& s, bool& out) {
        std::string t; t.reserve(s.size());
        for (char c: s) {
            t.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
        if (t=="true"||t=="1"||t=="yes"||t=="on")  { out = true;  return true; }
        if (t=="false"||t=="0"||t=="no"||t=="off") { out = false; return true; }
        return false;
    }
    static bool parse_int(const std::string& s, long long& out) {
        if (s.empty()) {
            return false;
        }
        char* end = nullptr; errno = 0;
        long long v = std::strtoll(s.c_str(), &end, 10);
        if (errno || end==s.c_str() || *end!='\0') {
            return false;
        }
        out = v; return true;
    }
    static void set_typed(json& obj, const std::string& k, const std::string& val) {
        bool bv; long long iv;
        if (parse_bool(val, bv)) {
            obj[k] = bv;
        }
        else if (parse_int(val, iv)) {
            obj[k] = iv;
        }
        else {
            obj[k] = val;
        }
    }

    static void merge_override(json& base, const json& override_json) {
        if (!base.is_object() || !override_json.is_object()) {
            return;
        }

        for (auto& [key, val] : override_json.items()) {
            auto base_it = base.find(key);
            if (base_it == base.end()) {
                if (val.is_array() && !val.empty() && val[0].is_object() && val[0].contains("id")) {
                    base[key] = val;
                }
                continue;
            }

            if (base_it->is_object() && val.is_object()) {
                merge_override(*base_it, val);
                continue;
            }

            if (base_it->is_array() && val.is_array()) {
                merge_group_override(*base_it, val);
                continue;
            }

            *base_it = val;
        }
    }

    static void merge_group_override(json& base_group, const json& override_group) {
        for (const auto& override_item : override_group) {
            if (!override_item.is_object()) {
                continue;
            }

            const auto id_it = override_item.find("id");
            if (id_it == override_item.end() || !id_it->is_string()) {
                continue;
            }
            const auto& override_id = id_it->get<std::string>();

            auto found = std::find_if(base_group.begin(), base_group.end(), [&](const json& item) {
                if (!item.is_object()) {
                    return false;
                }
                auto it = item.find("id");
                return it != item.end() && it->is_string() && it->get<std::string>() == override_id;
            });
            if (found != base_group.end()) {
                merge_override(*found, override_item);
            }
            else {
                base_group.push_back(override_item);
            }
        }
    }

    // INI: [section] or [group "id"]; key [:|=] value; comments start with # or ;
    static bool load_ini(const std::string& path, json& out) {
        std::ifstream in(path);
        if (!in.is_open()) {
            return false;
        }
        read_ini(in, out);
        return true;
    }

    static void read_ini(std::istream& in, json& out) {
        std::string line;
        std::string cur_section; // for [section]
        std::string cur_group;   // for [group "id"]
        std::string cur_id;
        json cur_obj = json::object();
        auto flush_group = [&](){
            if (!cur_group.empty() && !cur_id.empty()) {
                cur_obj["id"] = cur_id;
                out[cur_group].push_back(cur_obj);
            }
            cur_group.clear(); cur_id.clear(); cur_obj = json::object();
        };

        while (std::getline(in, line)) {
            if (!line.empty() && line.back()=='\r') {
                line.pop_back();
            }

            // strip line comments if the first non-space is # or ;
            std::string s = line;
            size_t i = 0; while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) {
                ++i;
            }
            if (i < s.size() && (s[i]=='#' || s[i]==';')) {
                continue;
            }
            size_t cpos = s.find_first_of("#;");
            if (cpos != std::string::npos) {
                s.erase(cpos);
            }

            trim(s);
            if (s.empty()) {
                continue;
            }

            if (s.front()=='[' && s.back()==']') {
                flush_group();
                cur_section.clear();
                std::string inside = s.substr(1, s.size()-2);
                trim(inside);
                size_t sp = inside.find_first_of(" \t");
                if (sp == std::string::npos) {
                    cur_section = inside; // [section]
                } else {
                    cur_group = inside.substr(0, sp); // [group "id"]
                    std::string rest = inside.substr(sp+1);
                    trim(rest);
                    cur_id = unquote(rest);
                }
                continue;
            }

            size_t pos = s.find_first_of("=:");
            if (pos == std::string::npos) {
                continue;
            }
            std::string key = s.substr(0, pos);
            std::string val = s.substr(pos+1);
            trim(key); trim(val);
            val = unquote(val);

            if (!cur_group.empty() && !cur_id.empty()) {
                set_typed(cur_obj, key, val);
            } else if (!cur_section.empty()) {
                set_typed(out[cur_section], key, val);
            } else {
                // no section: ignore
            }
        }
        flush_group();
    }

    std::string path_;
    std::string override_path_;
    json j_;
};
