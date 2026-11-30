// Borderlands 4 Trainer - Copyright (c) 2026 RipXic. Source-available, see LICENSE.
// Borderlands 4 Trainer - languages (ported from the Shadow of War trainer, 2026-11-30).
// One JSON file per language in the trainer's lang folder:
//   { "_language": "Deutsch", "_font": "", "English text": "translated text", ... }
// The English text itself is the key, so a missing or empty entry simply shows English and code needs no text ids.
// Keys with {1} {2}.. are patterns for messages with changing parts ("Skill tree restored ({1} points)").
// Files whose name starts with "_" (the template) are ignored. Only what is drawn is translated: ids, commands and
// trainer.log stay English. The chosen language is settings.json "language".
// Render thread (the panel and toasts are drawn there; a change is applied between two frames, then the fonts are
#include "common.h"
#include <fstream>
#include <unordered_map>
#include <algorithm>
#include <mutex>

namespace wb {
namespace {
std::recursive_mutex g_lmtx;
std::unordered_map<std::string, std::string> g_tr;
std::vector<std::pair<std::string, std::string>> g_pat;      // keys with {n}
std::vector<LangInfo> g_langs;
std::string g_code = "en", g_font_file, g_want;
bool g_apply = false, g_fonts_dirty = false;
ULONGLONG g_poll_at = 0;

std::wstring widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0); if (n) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
std::string narrow(const std::wstring& w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0); if (n) WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
std::string lang_dir() { return g_cfg.root + "\\lang"; }
bool read_json(const std::string& path, json& j, bool quiet = false) {
    std::ifstream f(path, std::ios::binary); if (!f) return false;
    try { j = json::parse(f); return j.is_object(); }
    catch (std::exception& e) { if (!quiet) log("[lang] %s is not valid JSON: %s", path.substr(path.find_last_of('\\') + 1).c_str(), e.what()); return false; }
}
// the language saved in settings.json (read straight from the file: the overlay-owning copy may be an older one)
std::string saved_language() {
    json j; if (!read_json(g_cfg.root + "\\settings.json", j, true)) return "en";
    return j.contains("language") && j["language"].is_string() ? j["language"].get<std::string>() : std::string("en");
}
// {n} placeholder at s[i]? -> its number (1-9), else 0
int hole(const std::string& s, size_t i) { return i + 2 < s.size() && s[i] == '{' && s[i + 2] == '}' && s[i + 1] >= '1' && s[i + 1] <= '9' ? s[i + 1] - '0' : 0; }

bool match(const std::string& key, const std::string& s, std::string (&part)[10]) {
    size_t k = 0, p = 0; int open = 0; size_t open_at = 0;
    while (k < key.size()) {
        if (const int h = hole(key, k)) { open = h; open_at = p; k += 3; continue; }
        size_t e = k; while (e < key.size() && !hole(key, e)) ++e;
        const std::string lit = key.substr(k, e - k);
        size_t at;
        if (open) { at = e == key.size() && s.size() >= lit.size() ? s.size() - lit.size() : s.find(lit, p);
                    if (at == std::string::npos || at < open_at || s.compare(at, lit.size(), lit) != 0) return false;
                    part[open] = s.substr(open_at, at - open_at); open = 0; }
        else { at = p; if (s.compare(at, lit.size(), lit) != 0) return false; }
        p = at + lit.size(); k = e;
    }
    if (open) { part[open] = s.substr(open_at); return true; }
    return p == s.size();
}
bool whole(const std::string& s, std::string& out) {
    auto it = g_tr.find(s);
    if (it != g_tr.end()) { out = it->second; return true; }
    for (auto& kv : g_pat) {
        std::string part[10];
        if (!match(kv.first, s, part)) continue;
        out.clear();
        for (size_t i = 0; i < kv.second.size(); ) {
            if (const int h = hole(kv.second, i)) { out += tr(part[h]); i += 3; } else out += kv.second[i++];
        }
        return true;
    }
    return false;
}

void load(const std::string& code) {
    g_tr.clear(); g_pat.clear(); g_font_file.clear(); g_code = "en";
    if (code.empty() || code == "en") return;
    const LangInfo* li = nullptr;
    for (auto& l : g_langs) if (l.code == code) li = &l;                     // only files that were listed (no paths)
    if (!li) { log("[lang] no lang\\%s.json - using English", code.c_str()); return; }
    json j; if (!read_json(lang_dir() + "\\" + li->code + ".json", j)) return;
    for (auto& kv : j.items()) {
        if (kv.key().empty() || kv.key()[0] == '_' || !kv.value().is_string()) continue;
        const std::string v = kv.value().get<std::string>();
        if (v.empty()) continue;
        bool pat = false; for (size_t i = 0; i < kv.key().size(); ++i) if (hole(kv.key(), i)) pat = true;
        if (pat) g_pat.push_back({ kv.key(), v }); else g_tr[kv.key()] = v;
    }
    // longest (most specific) pattern first
    std::sort(g_pat.begin(), g_pat.end(), [](auto& a, auto& b) { return a.first.size() > b.first.size(); });
    g_font_file = j.contains("_font") && j["_font"].is_string() ? j["_font"].get<std::string>() : std::string();
    if (g_font_file.find_first_of("\\/:") != std::string::npos) g_font_file.clear();       // a file name in lang\ only
    g_code = code;
    log("[lang] %s: %zu texts, %zu patterns", code.c_str(), g_tr.size(), g_pat.size());
}
void scan() {
    g_langs.clear(); g_langs.push_back({ "en", "English" });
    WIN32_FIND_DATAA fd{}; HANDLE h = FindFirstFileA((lang_dir() + "\\*.json").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::string n = fd.cFileName; if (n.empty() || n[0] == '_' || n.size() < 6) continue;
        const std::string code = n.substr(0, n.size() - 5);
        if (code == "en") continue;
        json j; if (!read_json(lang_dir() + "\\" + n, j)) continue;
        g_langs.push_back({ code, j.contains("_language") && j["_language"].is_string() ? j["_language"].get<std::string>() : code });
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(g_langs.begin() + 1, g_langs.end(), [](const LangInfo& a, const LangInfo& b) { return a.code < b.code; });
}
} // namespace

const char* tr(const char* s) {
    if (!s || g_code == "en") return s;
    std::lock_guard<std::recursive_mutex> lk(g_lmtx);
    auto it = g_tr.find(s);
    return it == g_tr.end() ? s : it->second.c_str();
}
std::string tr(const std::string& s) { return tr(s.c_str()); }
// an ImGui label "Text##id" / "Text###id": the text is translated, the widget id stays the same in every language
std::string tr_label(const char* s) {
    if (!s) return std::string();
    if (g_code == "en") return s;
    const std::string all = s; const size_t h = all.find("##");
    const std::string vis = h == std::string::npos ? all : all.substr(0, h);
    if (vis.empty()) return all;
    const std::string t = tr(vis);
    if (h != std::string::npos && all.compare(h, 3, "###") == 0) return t + all.substr(h);
    return t + "###" + all;
}

// messages: the whole text, a pattern, or "label - message" with each side on its own
std::string tr_msg(const std::string& s) {
    if (g_code == "en" || s.empty()) return s;
    std::lock_guard<std::recursive_mutex> lk(g_lmtx);
    std::string out;
    if (whole(s, out)) return out;
    for (size_t p = s.find(" - "); p != std::string::npos; p = s.find(" - ", p + 1)) {
        std::string l; if (!whole(s.substr(0, p), l)) continue;
        return l + " - " + tr_msg(s.substr(p + 3));
    }
    const size_t p = s.find(" - ");
    if (p != std::string::npos) return s.substr(0, p) + " - " + tr_msg(s.substr(p + 3));
    return s;
}

std::string upper_utf8(const std::string& s) { std::wstring w = widen(s); if (!w.empty()) CharUpperBuffW(&w[0], (DWORD)w.size()); return narrow(w); }
std::string lower_utf8(const std::string& s) { std::wstring w = widen(s); if (!w.empty()) CharLowerBuffW(&w[0], (DWORD)w.size()); return narrow(w); }

void lang_init() {
    std::lock_guard<std::recursive_mutex> lk(g_lmtx);
    scan(); load(saved_language()); g_poll_at = GetTickCount64() + 1000;
}
std::vector<LangInfo> lang_list() { std::lock_guard<std::recursive_mutex> lk(g_lmtx); return g_langs; }
std::string lang_code() { std::lock_guard<std::recursive_mutex> lk(g_lmtx); return g_code; }
std::string lang_font_file() { std::lock_guard<std::recursive_mutex> lk(g_lmtx); return g_font_file.empty() ? std::string() : lang_dir() + "\\" + g_font_file; }
void lang_request(const std::string& code) { std::lock_guard<std::recursive_mutex> lk(g_lmtx); g_want = code; g_apply = true; }
void lang_reload() { std::lock_guard<std::recursive_mutex> lk(g_lmtx); g_want = g_code; g_apply = true; }
// overlay, between two frames: true = texts changed, rebuild the fonts. Also picks up a language another copy saved.
bool lang_poll() {
    std::lock_guard<std::recursive_mutex> lk(g_lmtx);
    const ULONGLONG now = GetTickCount64();
    if (!g_apply && now >= g_poll_at) {
        g_poll_at = now + 1000;
        const std::string want = saved_language();
        if (want != g_code) { g_want = want; g_apply = true; }
    }
    if (!g_apply) return false;
    g_apply = false; scan(); load(g_want); g_fonts_dirty = true;
    return true;
}
// the font builder (dx12 present, before NewFrame): the texts changed since the fonts were made
bool lang_fonts_dirty() { std::lock_guard<std::recursive_mutex> lk(g_lmtx); lang_poll(); const bool d = g_fonts_dirty; g_fonts_dirty = false; return d; }
// every text the fonts must be able to draw (so only the letters in use are loaded, not whole alphabets)
std::string lang_glyph_text() {
    std::lock_guard<std::recursive_mutex> lk(g_lmtx);
    std::string t;
    auto add = [&](const std::string& s) { t += s; t += upper_utf8(s); };
    for (auto& kv : g_tr) add(kv.second);
    for (auto& kv : g_pat) add(kv.second);
    for (auto& l : g_langs) t += l.name;
    return t;
}

} // namespace wb
