// The Options pages' content, shared by the menus that show them: the title
// menu (options_row.cpp) and the camp menu's Misc. list (camp_options.cpp).
//
// The rows and their values are the runtime menu's (title_menu.h), so every
// menu shows the same settings; the labels are translated here
// (res/lang/*.toml [options]), English when a key is missing, and the rows
// are grouped into the pages' own categories (kLayout).
#pragma once

#include <cctype>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "battle_multipliers.h"
#include "lang.h"
#include "shared_story.h"
#include "title_hooks.h"
#include "title_menu.h"

namespace dq9::options {

// A page is a section path: "" the categories, "Controls" a category,
// "Controls/Keyboard" one of its own pages. A page lists its sub-pages
// (Category rows, to open them), then its options.
struct Row {
    enum class Kind { Category, Item, Back } kind = Kind::Back;
    std::string section;   // Category: the page it opens
    NdsTitleMenuRow item;  // Item
};

struct Model {
    std::string section;  // the page shown
    std::vector<Row> rows;
    std::map<std::string, uint32_t> cursor;  // per page
    // A page with more rows than fit (or with a break in kLayout) shows them
    // a part at a time: the part shown, per page, and (BuildRows) how many
    // parts the page has and the most rows a part has, Back included.
    std::map<std::string, uint32_t> part;
    uint32_t parts = 1;
    uint32_t tallest = 0;
    // Values asked for and not yet in the frontend's rows.
    std::map<std::string, int> pending;
    std::string signature;  // of the rows as the page last drew them
};

// The page `section` is in ("" for a category).
inline std::string Parent(const std::string& section) {
    const size_t slash = section.rfind('/');
    return slash == std::string::npos ? std::string() : section.substr(0, slash);
}

// A page's own name: the last part of its path.
inline std::string PageName(const std::string& section) {
    const size_t slash = section.rfind('/');
    return slash == std::string::npos ? section : section.substr(slash + 1);
}

inline std::string Slug(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (std::isalnum(static_cast<unsigned char>(c)))
            out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        else if (!out.empty() && out.back() != '_')
            out += '_';
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out;
}

// [options] `key` in the game's language, or `english`.
inline std::string Text(const std::string& key, const std::string& english) {
    const char* text = dq9::Tr("options", key.c_str(),
                               dq9::TextLanguage());
    return *text ? text : english;
}

inline bool IsNetplayToggle(const NdsTitleMenuRow& row) {
    return row.key == "netplay.enabled";
}

// The one Action row the pages show: the Discord sign-in (sign-out when
// signed in). Its label follows the account. The frontend enables it only
// while the lobby server wants a sign-in, so it is shown only then.
inline bool IsNetplayAccount(const NdsTitleMenuRow& row) {
    return row.key == "netplay.account";
}

// The companion app's rows (the runner's companion.h), there only in a build
// with the companion client: pairing, and the cloud save.
inline bool IsCompanionAccount(const NdsTitleMenuRow& row) {
    return row.key == "companion.account" || row.key == "companion.cloud";
}

inline bool Hidden(const NdsTitleMenuRow& row) {
    // Not shown: System (Resume and Quit) and, of Netplay, everything the
    // game does itself: hosting follows the Rapportal, joining is the game's
    // own host list, and the lobby is named after the host.
    // By key, not section: the pages move the Netplay rows into General.
    if (row.section == "System") return true;
    // The game has its own volume settings.
    if (row.key == "audio.volume") return true;
    // The Japanese release has its text in Japanese only (every language's
    // files hold it).
    if (row.key == "title.language" && dq9::TextLanguage() == 6u) return true;
    // The Netplay choice is always shown (its description says whether the
    // lobby server is up); the account row only while a sign-in is wanted or
    // held, which `enabled` tells.
    if (IsCompanionAccount(row)) return !row.enabled;
    if (row.key.rfind("netplay.", 0) == 0)
        return IsNetplayToggle(row) ? false
                                    : !IsNetplayAccount(row) || !row.enabled;
    return !row.enabled ||
           (row.type != NdsTitleMenuRowType::Bool &&
            row.type != NdsTitleMenuRowType::Int &&
            row.type != NdsTitleMenuRowType::Choice &&
            row.type != NdsTitleMenuRowType::Key);
}

// A row whose value left and right step (on the others they turn the part).
inline bool Steps(const Row& row) {
    return row.kind == Row::Kind::Item &&
           (row.item.type == NdsTitleMenuRowType::Bool ||
            row.item.type == NdsTitleMenuRowType::Int ||
            row.item.type == NdsTitleMenuRowType::Choice);
}

// Shown but not changeable: the battle multipliers and the shared story while
// visiting another player's world, where the host's values apply (and are
// shown).
inline bool LockedByHost(const NdsTitleMenuRow& row) {
    return dq9::IsHostSetting(row.key) && dq9::VisitingAnotherWorld();
}

// The shared story also for the host, as long as the portal is open.
inline bool Locked(const NdsTitleMenuRow& row) {
    return LockedByHost(row) || (row.key == "title.shared_story" &&
                                 dq9::SharedStoryLocked());
}

// The pages' layout: which category each row goes in, and the order of the
// categories (as they first appear here) and of the rows in each. The
// runtime menu groups its rows by where they come from (Display, Audio,
// Input, then every title setting in Game); the pages group them by what a
// player looks for, the most used first, and no page is left with only a row
// or two:
//   General   set once: language first, sound, Netplay
//   Display   what the picture looks like, resolution and frame rate first
//   Controls  a page for the pointer (mouse and touch), one for the
//             keyboard (the keys, in two parts: buttons, then the D-pad
//             and fast-forward),
//             and Swap A and B
//   Quality of life  intros, text speed, battle speed, quest limit, Zoom, last used
//             spells, abilities and items first, camera rotation, autosave,
//             shared story
//   Multipliers  battle damage, EXP, gold and drops, run speed
// Only the category changes: the keys, and so settings.toml, stay as they
// are. A row not named here (System, or one added later) comes after these
// in the runtime menu's order, in the page PageSection picks; Hidden() runs
// on the arranged rows. `part` starts a new part of the page at that row.
struct Placement {
    const char* key;
    const char* section;
    bool part = false;
};

inline constexpr Placement kLayout[] = {
    {"title.language", "General"},
    {"audio.mute", "General"},
    {"netplay.enabled", "General"},
    {"netplay.account", "General"},  // only while a sign-in is wanted
    {"discord.activity", "General"},  // only with Discord support
    {"companion.account", "General"},  // only with the companion client
    {"companion.cloud", "General"},
    {"display.second_display", "Display/Screen layout"},  // dual-screen only
    {"display.second_screen_size", "Display/Screen layout"},
    {"title.second_screen_over", "Display/Screen layout"},
    {"title.map_corner", "Display/Screen layout"},
    {"title.map_opacity", "Display/Screen layout"},
    {"title.battle_opacity", "Display/Screen layout"},
    {"title.battle_stats_pos", "Display/Screen layout"},
    {"display.fullscreen", "Display"},  // hidden on Android and the Switch: always on
    {"preset", "Display"},  // the Switch only (AddPreset)
    {"display.resolution_scale", "Display"},
    {"title.fps_mode", "Display"},
    {"title.ui_size", "Display"},
    {"title.camera_mode", "Display"},
    {"display.scaling", "Display"},
    {"display.show_fps", "Display"},
    {"display.smooth_3d", "Display"},  // never shown: fps_mode owns it
    {"title.mouse_friendly", "Controls/Pointer"},
    {"title.camera_buttons", "Controls/Pointer"},
    // Only with a keyboard to bind, and not with --keyboard-bindings.
    {"input.key_a", "Controls/Keyboard"},
    {"input.key_b", "Controls/Keyboard"},
    {"input.key_x", "Controls/Keyboard"},
    {"input.key_y", "Controls/Keyboard"},
    {"input.key_l", "Controls/Keyboard"},
    {"input.key_r", "Controls/Keyboard"},
    {"input.key_start", "Controls/Keyboard"},
    {"input.key_select", "Controls/Keyboard"},
    {"input.key_up", "Controls/Keyboard", true},
    {"input.key_down", "Controls/Keyboard"},
    {"input.key_left", "Controls/Keyboard"},
    {"input.key_right", "Controls/Keyboard"},
    {"input.key_fast_forward", "Controls/Keyboard"},  // also without the others
    {"input.swap_a_b", "Controls"},  // hidden with custom bindings
    {"title.ff_behavior", "Controls"},
    {"title.ff_speed", "Controls"},
    {"title.skip_intros", "Quality of life"},
    {"title.skip_text", "Quality of life"},
    {"title.battle_speed", "Quality of life"},
    {"title.unlimited_quests", "Quality of life"},
    {"title.zoom_indoors", "Quality of life"},
    {"title.whole_grottoes", "Quality of life"},
    {"title.chest_contents", "Quality of life"},
    {"title.detailed_models", "Quality of life"},
    {"title.special_costumes", "Quality of life"},
    {"title.hide_helmets", "Quality of life"},
    {"title.recent_commands", "Quality of life"},
    {"title.respec", "Quality of life"},
    {"title.unlock_camera_rotation", "Quality of life"},
    {"title.autosave", "Quality of life"},
    {"title.shared_story", "Quality of life"},
    {"title.mult_damage_dealt", "Multipliers"},
    {"title.mult_damage_taken", "Multipliers"},
    {"title.mult_exp", "Multipliers"},
    {"title.mult_gold", "Multipliers"},
    {"title.mult_drops", "Multipliers"},
    {"title.run_speed", "Multipliers"},
};

// The page for a row kLayout does not name.
inline std::string PageSection(const std::string& section) {
    if (section == "Input") return "Controls";
    if (section == "Game" || section == "Audio" || section == "Netplay" ||
        section == "Companion")
        return "General";
    return section;
}

// Whether kLayout starts a new part of its page at `key`.
inline bool StartsPart(const std::string& key) {
    for (const Placement& place : kLayout)
        if (key == place.key) return place.part;
    return false;
}

// The Screen layout rows that only matter with 2nd screen pos. set to Over,
// so they are not shown with Beside (value 0).
inline bool NeedsOverPosition(const std::string& key) {
    return key == "title.map_corner" || key == "title.map_opacity" ||
           key == "title.battle_opacity" || key == "title.battle_stats_pos";
}

inline bool SecondScreenIsOver(const Model& model,
                             const std::vector<NdsTitleMenuRow>& rows) {
    for (const NdsTitleMenuRow& row : rows) {
        if (row.key != "title.second_screen_over") continue;
        const auto it = model.pending.find(row.key);
        return (it != model.pending.end() ? it->second : row.value) != 0;
    }
    return true;
}

// `rows` in the pages' order, with the pages' sections.
inline std::vector<NdsTitleMenuRow> Arranged(std::vector<NdsTitleMenuRow> rows) {
    std::vector<NdsTitleMenuRow> out;
    out.reserve(rows.size());
    std::vector<bool> placed(rows.size(), false);
    for (const Placement& place : kLayout) {
        for (size_t i = 0; i < rows.size(); ++i) {
            if (placed[i] || rows[i].key != place.key) continue;
            placed[i] = true;
            rows[i].section = place.section;
            out.push_back(std::move(rows[i]));
            break;
        }
    }
    for (size_t i = 0; i < rows.size(); ++i) {
        if (placed[i]) continue;
        rows[i].section = PageSection(rows[i].section);
        out.push_back(std::move(rows[i]));
    }
    return out;
}

inline int ValueOf(const Model& model, const NdsTitleMenuRow& row) {
    if (LockedByHost(row)) return dq9::HostValue(row.key);
    const auto it = model.pending.find(row.key);
    return it != model.pending.end() ? it->second : row.value;
}

// The Preset row, on the Switch only. It is no setting: it has no value of its
// own to save, it shows which preset the rows it sets match (Custom for none)
// and changing it sets those rows.
#if defined(__SWITCH__)
inline constexpr bool kHasPresets = true;
#else
inline constexpr bool kHasPresets = false;
#endif

struct Preset {
    const char* name;
    int resolution_scale;  // display.resolution_scale, a percent
    int fps_mode;          // title.fps_mode: 0 Off, 1 Fast
};

inline constexpr Preset kPresets[] = {
    {"Quality", 100, 0},  // the defaults
    {"Balanced", 75, 1},
    {"Performance", 50, 1},
};
inline constexpr int kPresetCount =
    static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));
inline constexpr int kCustomPreset = kPresetCount;

inline bool IsPreset(const NdsTitleMenuRow& row) { return row.key == "preset"; }

// Adds the Preset row to the frontend's, when both rows it sets are there.
inline void AddPreset(const Model& model, std::vector<NdsTitleMenuRow>& rows) {
    if (!kHasPresets) return;
    const NdsTitleMenuRow* resolution = nullptr;
    const NdsTitleMenuRow* fps = nullptr;
    for (const NdsTitleMenuRow& row : rows) {
        if (row.key == "display.resolution_scale") resolution = &row;
        if (row.key == "title.fps_mode") fps = &row;
    }
    if (!resolution || !resolution->enabled || !fps || !fps->enabled) return;
    NdsTitleMenuRow preset;
    preset.key = "preset";
    preset.section = "Display";
    preset.label = "Preset";
    preset.description = "Sets the 60 FPS mode and the resolution scale together.";
    preset.type = NdsTitleMenuRowType::Choice;
    preset.maximum = kCustomPreset;
    preset.value = kCustomPreset;
    for (int i = 0; i < kPresetCount; ++i) {
        preset.choices.emplace_back(kPresets[i].name);
        preset.choice_values.push_back(i);
        if (ValueOf(model, *resolution) == kPresets[i].resolution_scale &&
            ValueOf(model, *fps) == kPresets[i].fps_mode)
            preset.value = i;
    }
    preset.choices.emplace_back("Custom");
    preset.choice_values.push_back(kCustomPreset);
    rows.push_back(std::move(preset));
}

inline int Step(const NdsTitleMenuRow& row) {
    int step = row.step > 0 ? row.step : 1;
    if ((row.maximum - row.minimum) / step > 40) step *= 10;
    return step;
}

inline std::string ValueText(const Model& model, const NdsTitleMenuRow& row) {
    const int value = ValueOf(model, row);
    switch (row.type) {
    case NdsTitleMenuRowType::Key:
        if (value < 0) return Text("v_press_a_key", "Press a key");
        return row.value_text.empty() ? Text("v_none", "None") : row.value_text;
    case NdsTitleMenuRowType::Bool:
        if (IsNetplayToggle(row))
            return value ? Text("v_online", "Online") : Text("v_local", "Local");
        return value ? Text("v_on", "On") : Text("v_off", "Off");
    case NdsTitleMenuRowType::Choice:
        for (size_t i = 0; i < row.choices.size(); ++i) {
            if (row.choice_values[i] == value)
                return Text("v_" + Slug(row.choices[i]), row.choices[i]);
        }
        return std::to_string(value);
    default: {
        const bool percent = row.key == "display.second_screen_size" ||
                             row.key == "title.map_opacity" ||
                             row.key == "title.battle_opacity";
        return std::to_string(value) + (percent ? "%" : "");
    }
    }
}

// The companion rows' labels, worded in English by the runner (companion.cpp
// refresh, cloud_label): each wording has its key; "{}" stands for an account
// or a device name.
inline std::string CompanionText(const std::string& label) {
    static const struct { const char* english; const char* key; } kTexts[] = {
        {"Pair with the companion app", "companion_pair"},
        {"Pairing: asking the server", "companion_asking"},
        {"Pair here ({})", "companion_scan"},
        {"Pairing: see the browser", "companion_browser"},
        {"Pairing failed: press to try again", "companion_failed"},
        {"Press again to unpair", "companion_confirm"},
        {"Unpair ({})", "companion_unpair"},
        {"Cloud save: after pairing", "cloud_off"},
        {"Cloud save: checking", "cloud_checking"},
        {"Cloud save: up to date", "cloud_synced"},
        {"Cloud save: waiting to upload", "cloud_uploading"},
        {"Load the cloud save ({})", "cloud_newer"},
        {"Press again: unsaved play is lost", "cloud_confirm"},
        {"Cloud save: playing on {}", "cloud_elsewhere"},
        {"Cloud save: off, the game is open twice", "cloud_locked"},
        {"Cloud save: not on this server", "cloud_unavailable"},
    };
    for (const auto& t : kTexts) {
        const std::string english = t.english;
        const size_t at = english.find("{}");
        if (at == std::string::npos) {
            if (label == english) return Text(t.key, label);
            continue;
        }
        const std::string head = english.substr(0, at), tail = english.substr(at + 2);
        if (label.size() < head.size() + tail.size() ||
            label.compare(0, head.size(), head) != 0 ||
            label.compare(label.size() - tail.size(), tail.size(), tail) != 0)
            continue;
        std::string text = Text(t.key, english);
        const size_t slot = text.find("{}");
        if (slot != std::string::npos)
            text.replace(slot, 2, label.substr(head.size(), label.size() - head.size() - tail.size()));
        return text;
    }
    return label;
}

// The account row's label, which the runner words in English and changes with
// the sign-in (netplay_menu.cpp refresh_label): each wording has its key.
inline std::string AccountText(const std::string& label) {
    if (label == "Sign in with Discord")
        return Text("account_sign_in", label);
    if (label == "Signing in: see the browser")
        return Text("account_signing_in", label);
    if (label == "Press again to sign out")
        return Text("account_confirm", label);
    const std::string head = "Sign out (";
    if (label.size() > head.size() && label.compare(0, head.size(), head) == 0 &&
        label.back() == ')') {
        std::string text = Text("account_sign_out", "Sign out ({})");
        const size_t at = text.find("{}");
        if (at != std::string::npos)
            text.replace(at, 2, label.substr(head.size(),
                                             label.size() - head.size() - 1));
        return text;
    }
    return label;
}

inline std::string RowText(const Model& model, const Row& row) {
    switch (row.kind) {
    case Row::Kind::Category:
        return Text("cat_" + Slug(row.section), PageName(row.section));
    case Row::Kind::Item:
        if (IsNetplayAccount(row.item)) return AccountText(row.item.label);
        if (IsCompanionAccount(row.item)) return CompanionText(row.item.label);
        if (row.item.type == NdsTitleMenuRowType::Action)
            return Text(Slug(row.item.key), row.item.label);
        return Text(Slug(row.item.key), row.item.label) + ": " +
               ValueText(model, row.item);
    default:
        return Text("back", "Back");
    }
}

// The row's description, on one line ("" for Back).
inline std::string DescriptionText(const Model& model, const Row& row) {
    switch (row.kind) {
    case Row::Kind::Category:
        return Text("d_cat_" + Slug(row.section), "");
    case Row::Kind::Item:
        if (LockedByHost(row.item))
            return Text("d_locked_by_host", "Set by the host.");
        if (Locked(row.item))
            return Text("d_locked_by_portal",
                        "It can't be changed while the portal is open.");
        if (IsNetplayToggle(row.item)) {  // its description is the server's state
            // Local never contacts the server: no status to show.
            if (ValueOf(model, row.item) == 0)
                return Text("d_netplay_enabled", "");
            return Text("d_netplay_enabled", "") + " " +
                   Text("server_status", "Server status:") + " " +
                   Text("server_" + row.item.description, row.item.description);
        }
        // The keyboard's rows share theirs, but for one with its own.
        if (row.item.type == NdsTitleMenuRowType::Key) {
            const std::string own = Text("d_" + Slug(row.item.key), "");
            return own.empty() ? Text("d_input_key", row.item.description) : own;
        }
        return Text("d_" + Slug(row.item.key), row.item.description);
    default:
        return "";
    }
}

// `text` in at most `max_lines` lines of `line_chars` characters (a <tag>
// counts as one, a two-byte Shift JIS character of the Japanese text as two:
// it is twice as wide, and a line may break after it).
inline std::vector<std::string> Wrap(const std::string& text, size_t line_chars,
                                     size_t max_lines) {
    std::vector<std::string> lines;
    std::string line, word;
    size_t width = 0, word_width = 0;
    bool space = false;  // a space comes before `word`
    auto flush = [&]() {
        if (word.empty()) return;
        const size_t gap = !line.empty() && space ? 1 : 0;
        if (!line.empty() && width + gap + word_width > line_chars) {
            lines.push_back(line);
            line.clear();
            width = 0;
        }
        if (!line.empty() && space) {
            line += ' ';
            ++width;
        }
        line += word;
        width += word_width;
        word.clear();
        word_width = 0;
        space = false;
    };
    for (size_t i = 0; i < text.size() && lines.size() < max_lines; ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == ' ') {
            flush();
            space = true;
        } else if (((c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC)) &&
                   i + 1 < text.size()) {
            flush();
            word = text.substr(i, 2);
            word_width = 2;
            ++i;
            flush();
        } else if (c == '<') {
            const size_t close = text.find('>', i);
            const size_t end = close == std::string::npos ? i : close;
            word += text.substr(i, end - i + 1);
            ++word_width;
            i = end;
        } else {
            word += static_cast<char>(c);
            ++word_width;
        }
    }
    flush();
    if (!line.empty() && lines.size() < max_lines) lines.push_back(line);
    return lines;
}

// The rows of the model's page, of the part shown: at most `max_rows`, with
// a Back row at the end when `back` is set. A page with more is shown in
// parts, as is one with a part break in kLayout; model.parts and
// model.tallest tell how many there are and how tall the tallest is.
inline void BuildRows(Model& model, size_t max_rows, bool back = true) {
    model.rows.clear();
    std::vector<NdsTitleMenuRow> published = nds_title_menu_rows();
    // A value the frontend now reports needs no override any more.
    for (const NdsTitleMenuRow& row : published) {
        const auto it = model.pending.find(row.key);
        if (it != model.pending.end() && it->second == row.value)
            model.pending.erase(it);
    }
    AddPreset(model, published);
    const std::vector<NdsTitleMenuRow> all = Arranged(std::move(published));
    const std::string& page = model.section;
    const std::string prefix = page.empty() ? std::string() : page + "/";
    const size_t per_part = max_rows > (back ? 1u : 0u)
        ? max_rows - (back ? 1u : 0u) : 1u;
    std::vector<std::vector<Row>> parts(1);
    for (const NdsTitleMenuRow& row : all) {
        if (Hidden(row)) continue;
        if (NeedsOverPosition(row.key) && !SecondScreenIsOver(model, all))
            continue;
        Row r;
        if (row.section == page) {
            r.kind = Row::Kind::Item;
            r.item = row;
            if (StartsPart(row.key) && !parts.back().empty())
                parts.emplace_back();
        } else if (row.section.compare(0, prefix.size(), prefix) == 0) {
            // A row of a page under this one: that page's row, once.
            const size_t slash = row.section.find('/', prefix.size());
            r.kind = Row::Kind::Category;
            r.section = row.section.substr(0, slash);
            bool seen = false;
            for (const std::vector<Row>& part : parts)
                for (const Row& other : part)
                    seen |= other.kind == Row::Kind::Category &&
                            other.section == r.section;
            if (seen) continue;
        } else {
            continue;
        }
        if (parts.back().size() >= per_part) parts.emplace_back();
        parts.back().push_back(std::move(r));
    }
    model.parts = static_cast<uint32_t>(parts.size());
    model.tallest = 0;
    for (const std::vector<Row>& part : parts) {
        const uint32_t rows = static_cast<uint32_t>(part.size() + (back ? 1 : 0));
        if (rows > model.tallest) model.tallest = rows;
    }
    uint32_t& shown = model.part[page];
    if (shown >= model.parts) shown = model.parts - 1;
    model.rows = std::move(parts[shown]);
    if (back) model.rows.emplace_back();
}

// Shows the next (+1) or previous (-1) part of the page, wrapping. True when
// the page has parts.
inline bool TurnPart(Model& model, int direction) {
    if (model.parts <= 1) return false;
    uint32_t& shown = model.part[model.section];
    shown = static_cast<uint32_t>(
        (static_cast<int>(shown) + direction + static_cast<int>(model.parts)) %
        static_cast<int>(model.parts));
    return true;
}

// What the page shows (every row's text and description), to tell when the
// frontend's rows changed under it (the Netplay account, the server status).
inline std::string Signature(const Model& model) {
    std::string out;
    for (const Row& row : model.rows) {
        out += RowText(model, row);
        out += '\x01';
        out += DescriptionText(model, row);
        out += '\x02';
    }
    return out;
}

inline bool SetValue(Model& model, const NdsTitleMenuRow& row, int value) {
    if (value == ValueOf(model, row)) return false;
    // Turned on by the answer, if at all: the row then follows by itself, once
    // an "off" asked for before no longer stands for its value.
    if (row.key == "title.shared_story" && value != 0) {
        model.pending.erase(row.key);
        dq9::AskSharedStory();
        return false;
    }
    model.pending[row.key] = value;
    nds_title_menu_set(row.key, value);
    return true;
}

// Steps the Preset row. Custom cannot be picked, only left: choosing wraps
// past it, and left and right stop at the ends.
inline bool ChangePreset(Model& model, int current, int direction) {
    const int next = direction == 0
        ? (current >= kPresetCount - 1 ? 0 : current + 1)
        : current + direction;
    if (next < 0 || next >= kPresetCount) return false;
    const auto set = [&model](const char* key, int value) {
        model.pending[key] = value;
        nds_title_menu_set(key, value);
    };
    set("display.resolution_scale", kPresets[next].resolution_scale);
    set("title.fps_mode", kPresets[next].fps_mode);
    return true;
}

// Steps the row's value. direction: -1 left, +1 right, 0 chosen (steps
// forward and wraps). True when the value changed.
inline bool Change(Model& model, const NdsTitleMenuRow& row, int direction) {
    if (Locked(row)) return false;
    const int value = ValueOf(model, row);
    if (IsPreset(row)) return ChangePreset(model, value, direction);
    switch (row.type) {
    case NdsTitleMenuRowType::Bool:
        return SetValue(model, row, direction == 0 ? !value : direction > 0);
    case NdsTitleMenuRowType::Choice: {
        const int count = static_cast<int>(row.choices.size());
        if (!count) return false;
        int index = 0;
        for (int i = 0; i < count; ++i)
            if (row.choice_values[static_cast<size_t>(i)] == value) index = i;
        if (direction == 0)
            index = (index + 1) % count;
        else
            index += direction;
        if (index < 0 || index >= count) return false;
        return SetValue(model, row, row.choice_values[static_cast<size_t>(index)]);
    }
    case NdsTitleMenuRowType::Int: {
        int next = value + Step(row) * (direction == 0 ? 1 : direction);
        if (direction == 0 && value >= row.maximum) next = row.minimum;
        if (next > row.maximum) next = row.maximum;
        if (next < row.minimum) next = row.minimum;
        return SetValue(model, row, next);
    }
    case NdsTitleMenuRowType::Action:
        // Chosen only: left and right do not sign in or out.
        if (direction != 0 ||
            (!IsNetplayAccount(row) && !IsCompanionAccount(row)))
            return false;
        nds_title_menu_run(row.key);
        return true;
    case NdsTitleMenuRowType::Key:
        // Chosen: the frontend waits for the key (the row says so a frame
        // later), and chosen again stops waiting.
        if (direction != 0) return false;
        nds_title_menu_run(row.key);
        return true;
    default:
        return false;
    }
}

inline void WriteString(uint32_t address, uint32_t size, const std::string& text) {
    const uint32_t len = static_cast<uint32_t>(
        text.size() < size ? text.size() : size - 1u);
    for (uint32_t i = 0; i < len; ++i)
        bus_write_u8(address + i, static_cast<uint8_t>(text[i]));
    bus_write_u8(address + len, 0u);
}

}  // namespace dq9::options
