// SPDX-License-Identifier: GPL-3.0-or-later
#include "japanese.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <array>
#include <unordered_map>

namespace yomi::ja {

namespace {

constexpr bool in_range(char32_t cp, char32_t lo, char32_t hi) {
    return cp >= lo && cp <= hi;
}

bool is_small_kana(char32_t cp) {
    static constexpr std::array<char32_t, 16> small = {
        U'ぁ', U'ぃ', U'ぅ', U'ぇ', U'ぉ', U'ゃ', U'ゅ', U'ょ',
        U'ァ', U'ィ', U'ゥ', U'ェ', U'ォ', U'ャ', U'ュ', U'ョ'
    };
    return std::find(small.begin(), small.end(), cp) != small.end();
}

char32_t prolonged_sound_mark_to_vowel(char32_t prev) {
    // Exact vowel mapping from Yomitan japanese.js
    static const std::unordered_map<char32_t, char32_t> vowel_map = {
        {U'あ', U'あ'}, {U'ぁ', U'あ'}, {U'か', U'あ'}, {U'が', U'あ'}, {U'さ', U'あ'}, {U'ざ', U'あ'},
        {U'た', U'あ'}, {U'だ', U'あ'}, {U'な', U'あ'}, {U'は', U'あ'}, {U'ば', U'あ'}, {U'ぱ', U'あ'},
        {U'ま', U'あ'}, {U'や', U'あ'}, {U'ゃ', U'あ'}, {U'ら', U'あ'}, {U'わ', U'あ'}, {U'ゎ', U'あ'},
        {U'い', U'い'}, {U'ぃ', U'い'}, {U'き', U'い'}, {U'ぎ', U'い'}, {U'し', U'い'}, {U'じ', U'い'},
        {U'ち', U'い'}, {U'ぢ', U'い'}, {U'に', U'い'}, {U'ひ', U'い'}, {U'び', U'い'}, {U'ぴ', U'い'},
        {U'み', U'い'}, {U'り', U'い'}, {U'ゐ', U'い'},
        {U'う', U'う'}, {U'ぅ', U'う'}, {U'く', U'う'}, {U'ぐ', U'う'}, {U'す', U'う'}, {U'ず', U'う'},
        {U'つ', U'う'}, {U'づ', U'う'}, {U'ぬ', U'う'}, {U'ふ', U'う'}, {U'ぶ', U'う'}, {U'ぷ', U'う'},
        {U'む', U'う'}, {U'ゆ', U'う'}, {U'ゅ', U'う'}, {U'る', U'う'}, {U'ゔ', U'う'},
        {U'え', U'え'}, {U'ぇ', U'え'}, {U'け', U'え'}, {U'げ', U'え'}, {U'せ', U'え'}, {U'ぜ', U'え'},
        {U'て', U'え'}, {U'で', U'え'}, {U'ね', U'え'}, {U'へ', U'え'}, {U'べ', U'え'}, {U'ぺ', U'え'},
        {U'め', U'え'}, {U'れ', U'え'}, {U'ゑ', U'え'},
        {U'お', U'う'}, {U'ぉ', U'う'}, {U'こ', U'う'}, {U'ご', U'う'}, {U'そ', U'う'}, {U'ぞ', U'う'},
        {U'と', U'う'}, {U'ど', U'う'}, {U'の', U'う'}, {U'ほ', U'う'}, {U'ぼ', U'う'}, {U'ぽ', U'う'},
        {U'も', U'う'}, {U'よ', U'う'}, {U'ょ', U'う'}, {U'ろ', U'う'}, {U'を', U'う'}
    };
    auto it = vowel_map.find(prev);
    return it == vowel_map.end() ? U'ー' : it->second;
}

char32_t apply_dakuten(char32_t cp, bool handakuten) {
    if (handakuten) {
        if (cp == U'は' || cp == U'ひ' || cp == U'ふ' || cp == U'へ' || cp == U'ほ' ||
            cp == U'ハ' || cp == U'ヒ' || cp == U'フ' || cp == U'ヘ' || cp == U'ホ') {
            return cp + 2;
        }
        return 0;
    }
    if ((cp >= U'か' && cp <= U'ち' && (cp - U'か') % 2 == 0) ||
        (cp >= U'つ' && cp <= U'と' && (cp - U'つ') % 2 == 0) ||
        (cp >= U'は' && cp <= U'ほ' && (cp - U'は') % 3 == 0) ||
        (cp >= U'カ' && cp <= U'チ' && (cp - U'カ') % 2 == 0) ||
        (cp >= U'ツ' && cp <= U'ト' && (cp - U'ツ') % 2 == 0) ||
        (cp >= U'ハ' && cp <= U'ホ' && (cp - U'ハ') % 3 == 0)) {
        return cp + 1;
    }
    if (cp == U'う') return U'ゔ';
    if (cp == U'ウ') return U'ヴ';
    return 0;
}

} // namespace

bool is_codepoint_hiragana(char32_t cp) {
    return in_range(cp, 0x3040, 0x309F);
}

bool is_codepoint_katakana(char32_t cp) {
    return in_range(cp, 0x30A0, 0x30FF) || in_range(cp, 0x31F0, 0x31FF) || in_range(cp, 0xFF65, 0xFF9F);
}

bool is_codepoint_kana(char32_t cp) {
    return is_codepoint_hiragana(cp) || is_codepoint_katakana(cp);
}

bool is_codepoint_kanji(char32_t cp) {
    return in_range(cp, 0x4E00, 0x9FFF) ||
           in_range(cp, 0x3400, 0x4DBF) ||
           in_range(cp, 0xF900, 0xFAFF) ||
           in_range(cp, 0x20000, 0x2A6DF) ||
           in_range(cp, 0x2A700, 0x2B73F) ||
           in_range(cp, 0x2B740, 0x2B81F) ||
           cp == 0x3005; // 々 iteration mark
}

bool is_codepoint_japanese_letter(char32_t cp) {
    return is_codepoint_hiragana(cp) || is_codepoint_katakana(cp) || is_codepoint_kanji(cp) ||
           cp == U'々' || cp == U'〻' || cp == U'ヶ' || cp == U'ー' || cp == U'ゝ' || cp == U'ゞ';
}

bool is_codepoint_japanese(char32_t cp) {
    return is_codepoint_kana(cp) || is_codepoint_kanji(cp) ||
           in_range(cp, 0x3000, 0x303F) || in_range(cp, 0xFF00, 0xFFEF);
}

bool is_string_entirely_kana(std::string_view str) {
    auto u32 = utf8::decode(str);
    if (u32.empty()) return false;
    for (char32_t cp : u32) {
        if (!is_codepoint_kana(cp) && cp != U'ー') return false;
    }
    return true;
}

bool is_string_partially_japanese(std::string_view str) {
    for (char32_t cp : utf8::decode(str)) {
        if (is_codepoint_japanese(cp)) return true;
    }
    return false;
}

std::string convert_katakana_to_hiragana(std::string_view text, bool keep_prolonged_sound_marks) {
    auto u32 = utf8::decode(text);
    std::u32string out;
    out.reserve(u32.size());
    char32_t prev = 0;
    for (char32_t cp : u32) {
        if (cp == U'ー' && !keep_prolonged_sound_marks && prev != 0) {
            char32_t v = prolonged_sound_mark_to_vowel(prev);
            out.push_back(v);
            prev = v;
        } else if (cp >= 0x30A1 && cp <= 0x30F6) {
            char32_t h = cp - 0x60;
            out.push_back(h);
            prev = h;
        } else {
            out.push_back(cp);
            prev = cp;
        }
    }
    return utf8::encode(out);
}

std::string convert_hiragana_to_katakana(std::string_view text) {
    auto u32 = utf8::decode(text);
    for (char32_t& cp : u32) {
        if (cp >= 0x3041 && cp <= 0x3096) cp += 0x60;
    }
    return utf8::encode(u32);
}

std::string convert_half_width_kana_to_full_width(std::string_view text) {
    static constexpr std::array<char32_t, 63> hw_map = {
        U'。', U'「', U'」', U'、', U'・', U'ヲ', U'ァ', U'ィ', U'ゥ', U'ェ', U'ォ', U'ャ', U'ュ', U'ョ', U'ッ',
        U'ー', U'ア', U'イ', U'ウ', U'エ', U'オ', U'カ', U'キ', U'ク', U'ケ', U'コ', U'サ', U'シ', U'ス', U'セ',
        U'ソ', U'タ', U'チ', U'ツ', U'テ', U'ト', U'ナ', U'ニ', U'ヌ', U'ネ', U'ノ', U'ハ', U'ヒ', U'フ', U'ヘ',
        U'ホ', U'マ', U'ミ', U'ム', U'メ', U'モ', U'ヤ', U'ユ', U'ヨ', U'ラ', U'リ', U'ル', U'レ', U'ロ', U'ワ',
        U'ン', U'゛', U'゜'
    };
    auto u32 = utf8::decode(text);
    std::u32string out;
    out.reserve(u32.size());
    for (size_t i = 0; i < u32.size(); ++i) {
        char32_t cp = u32[i];
        if (cp >= 0xFF61 && cp <= 0xFF9F) {
            char32_t mapped = hw_map[static_cast<size_t>(cp - 0xFF61)];
            if (i + 1 < u32.size() && (u32[i + 1] == 0xFF9E || u32[i + 1] == 0xFF9F)) {
                char32_t combined = apply_dakuten(mapped, u32[i + 1] == 0xFF9F);
                if (combined != 0) {
                    out.push_back(combined);
                    ++i;
                    continue;
                }
            }
            out.push_back(mapped);
        } else {
            out.push_back(cp);
        }
    }
    return utf8::encode(out);
}

std::string convert_full_width_alphanumeric_to_normal(std::string_view text) {
    auto u32 = utf8::decode(text);
    for (char32_t& cp : u32) {
        if (cp >= 0xFF01 && cp <= 0xFF5E) cp -= 0xFEE0;
        else if (cp == 0x3000) cp = U' ';
    }
    return utf8::encode(u32);
}

std::string convert_alphanumeric_to_full_width(std::string_view text) {
    auto u32 = utf8::decode(text);
    for (char32_t& cp : u32) {
        if ((cp >= U'0' && cp <= U'9') || (cp >= U'A' && cp <= U'Z') || (cp >= U'a' && cp <= U'z')) {
            cp += 0xFEE0;
        }
    }
    return utf8::encode(u32);
}

std::string normalize_combining_characters(std::string_view text) {
    auto u32 = utf8::decode(text);
    std::u32string out;
    out.reserve(u32.size());
    for (size_t i = 0; i < u32.size(); ++i) {
        if (i + 1 < u32.size() && (u32[i + 1] == 0x3099 || u32[i + 1] == 0x309A)) {
            char32_t combined = apply_dakuten(u32[i], u32[i + 1] == 0x309A);
            if (combined != 0) {
                out.push_back(combined);
                ++i;
                continue;
            }
        }
        out.push_back(u32[i]);
    }
    return utf8::encode(out);
}

std::string collapse_emphatic_sequences(std::string_view text, bool full_collapse) {
    auto u32 = utf8::decode(text);
    std::u32string out;
    out.reserve(u32.size());
    auto is_emphatic = [](char32_t cp) {
        return cp == U'っ' || cp == U'ッ' || cp == U'ー' || cp == U'〜' || cp == U'～';
    };
    size_t i = 0;
    while (i < u32.size()) {
        char32_t cp = u32[i];
        if (is_emphatic(cp)) {
            size_t j = i;
            while (j < u32.size() && u32[j] == cp) ++j;
            if (!full_collapse) {
                out.push_back(cp);
            }
            i = j;
        } else {
            out.push_back(cp);
            ++i;
        }
    }
    return utf8::encode(out);
}

std::string convert_romaji_to_hiragana(std::string_view text) {
    static const std::vector<std::pair<std::string_view, std::string_view>> table = {
        {"kya", "きゃ"}, {"kyu", "きゅ"}, {"kyo", "きょ"},
        {"sha", "しゃ"}, {"shu", "しゅ"}, {"sho", "しょ"}, {"sya", "しゃ"}, {"syu", "しゅ"}, {"syo", "しょ"},
        {"cha", "ちゃ"}, {"chu", "ちゅ"}, {"cho", "ちょ"}, {"tya", "ちゃ"}, {"tyu", "ちゅ"}, {"tyo", "ちょ"},
        {"nya", "にゃ"}, {"nyu", "にゅ"}, {"nyo", "にょ"},
        {"hya", "ひゃ"}, {"hyu", "ひゅ"}, {"hyo", "ひょ"},
        {"mya", "みゃ"}, {"myu", "みゅ"}, {"myo", "みょ"},
        {"rya", "りゃ"}, {"ryu", "りゅ"}, {"ryo", "りょ"},
        {"gya", "ぎゃ"}, {"gyu", "ぎゅ"}, {"gyo", "ぎょ"},
        {"ja", "じゃ"}, {"ju", "じゅ"}, {"jo", "じょ"}, {"jya", "じゃ"}, {"jyu", "じゅ"}, {"jyo", "じょ"},
        {"bya", "びゃ"}, {"byu", "びゅ"}, {"byo", "びょ"},
        {"pya", "ぴゃ"}, {"pyu", "ぴゅ"}, {"pyo", "ぴょ"},
        {"shi", "し"}, {"chi", "ち"}, {"tsu", "つ"}, {"fu", "ふ"},
        {"ka", "か"}, {"ki", "き"}, {"ku", "く"}, {"ke", "け"}, {"ko", "こ"},
        {"sa", "さ"}, {"si", "し"}, {"su", "す"}, {"se", "せ"}, {"so", "そ"},
        {"ta", "た"}, {"ti", "ち"}, {"tu", "つ"}, {"te", "て"}, {"to", "と"},
        {"na", "な"}, {"ni", "に"}, {"nu", "ぬ"}, {"ne", "ね"}, {"no", "の"},
        {"ha", "は"}, {"hi", "ひ"}, {"hu", "ふ"}, {"he", "へ"}, {"ho", "ほ"},
        {"ma", "ま"}, {"mi", "み"}, {"mu", "む"}, {"me", "め"}, {"mo", "も"},
        {"ya", "や"}, {"yu", "ゆ"}, {"yo", "よ"},
        {"ra", "ら"}, {"ri", "り"}, {"ru", "る"}, {"re", "れ"}, {"ro", "ろ"},
        {"wa", "わ"}, {"wo", "を"},
        {"ga", "が"}, {"gi", "ぎ"}, {"gu", "ぐ"}, {"ge", "げ"}, {"go", "ご"},
        {"za", "ざ"}, {"zi", "じ"}, {"ji", "じ"}, {"zu", "ず"}, {"ze", "ぜ"}, {"zo", "ぞ"},
        {"da", "だ"}, {"di", "ぢ"}, {"du", "づ"}, {"de", "で"}, {"do", "ど"},
        {"ba", "ば"}, {"bi", "び"}, {"bu", "ぶ"}, {"be", "べ"}, {"bo", "ぼ"},
        {"pa", "ぱ"}, {"pi", "ぴ"}, {"pu", "ぷ"}, {"pe", "ぺ"}, {"po", "ぽ"},
        {"nn", "ん"}, {"n'", "ん"},
        {"a", "あ"}, {"i", "い"}, {"u", "う"}, {"e", "え"}, {"o", "お"}
    };
    std::string lower;
    lower.reserve(text.size());
    for (char c : text) {
        if (c >= 'A' && c <= 'Z') lower.push_back(static_cast<char>(c - 'A' + 'a'));
        else lower.push_back(c);
    }
    std::string out;
    size_t i = 0;
    while (i < lower.size()) {
        // Double consonant -> っ
        if (i + 1 < lower.size() && lower[i] == lower[i + 1] &&
            lower[i] >= 'a' && lower[i] <= 'z' &&
            lower[i] != 'a' && lower[i] != 'i' && lower[i] != 'u' && lower[i] != 'e' && lower[i] != 'o' && lower[i] != 'n') {
            out.append("っ");
            ++i;
            continue;
        }
        bool matched = false;
        for (const auto& [rom, kana] : table) {
            if (lower.substr(i, rom.size()) == rom) {
                out.append(kana);
                i += rom.size();
                matched = true;
                break;
            }
        }
        if (!matched) {
            if (lower[i] == 'n') {
                out.append("ん");
            } else {
                out.push_back(lower[i]);
            }
            ++i;
        }
    }
    return out;
}

std::vector<std::string> get_kana_morae(std::string_view text) {
    auto u32 = utf8::decode(text);
    std::vector<std::string> morae;
    for (size_t i = 0; i < u32.size(); ++i) {
        if (i > 0 && is_small_kana(u32[i]) && !morae.empty()) {
            utf8::append_codepoint(morae.back(), u32[i]);
        } else {
            morae.push_back(utf8::encode_one(u32[i]));
        }
    }
    return morae;
}

bool is_mora_pitch_high(size_t mora_index, int pitch_position) {
    // Exact Yomitan pitch accent rule:
    // 0 (Heiban): L H H H ...
    // 1 (Atamadaka): H L L L ...
    // N > 1 (Nakadaka/Odaka): L H ... H(N-1) L L ...
    if (pitch_position == 0) return mora_index > 0;
    if (pitch_position == 1) return mora_index < 1;
    return mora_index > 0 && static_cast<int>(mora_index) < pitch_position;
}

std::string get_pitch_category(std::string_view reading, int pitch_position, bool is_verb_or_adj) {
    if (pitch_position == 0) return "heiban";
    if (is_verb_or_adj) return "kifuku";
    if (pitch_position == 1) return "atamadaka";
    auto morae = get_kana_morae(reading);
    if (pitch_position >= static_cast<int>(morae.size())) return "odaka";
    return "nakadaka";
}

std::vector<FuriganaSegment> distribute_furigana(std::string_view term, std::string_view reading) {
    if (reading.empty() || term == reading) {
        return {{std::string(term), ""}};
    }
    auto t32 = utf8::decode(term);
    auto r32 = utf8::decode(reading);
    if (t32.empty()) return {};

    // Normalize both to hiragana for kana matching
    auto to_hira = [](char32_t cp) -> char32_t {
        return (cp >= 0x30A1 && cp <= 0x30F6) ? (cp - 0x60) : cp;
    };

    // Strip common kana prefix and suffix (handles 98%+ of Japanese words cleanly, e.g. 食べる, 美しい, お母さん)
    size_t t_start = 0, r_start = 0;
    while (t_start < t32.size() && r_start < r32.size() &&
           is_codepoint_kana(t32[t_start]) && to_hira(t32[t_start]) == to_hira(r32[r_start])) {
        ++t_start;
        ++r_start;
    }

    size_t t_end = t32.size(), r_end = r32.size();
    while (t_end > t_start && r_end > r_start &&
           is_codepoint_kana(t32[t_end - 1]) && to_hira(t32[t_end - 1]) == to_hira(r32[r_end - 1])) {
        --t_end;
        --r_end;
    }

    std::vector<FuriganaSegment> segs;
    if (t_start > 0) {
        segs.push_back({utf8::encode(std::u32string_view(t32).substr(0, t_start)), ""});
    }
    if (t_end > t_start) {
        std::string mid_term = utf8::encode(std::u32string_view(t32).substr(t_start, t_end - t_start));
        std::string mid_read = utf8::encode(std::u32string_view(r32).substr(r_start, r_end - r_start));
        if (mid_term == mid_read) {
            segs.push_back({mid_term, ""});
        } else {
            segs.push_back({mid_term, mid_read});
        }
    }
    if (t_end < t32.size()) {
        segs.push_back({utf8::encode(std::u32string_view(t32).substr(t_end)), ""});
    }
    return segs;
}

std::string furigana_to_html(const std::vector<FuriganaSegment>& segments) {
    std::string out;
    for (const auto& s : segments) {
        if (s.reading.empty()) {
            out.append(utf8::html_escape(s.text));
        } else {
            out.append("<ruby>");
            out.append(utf8::html_escape(s.text));
            out.append("<rt>");
            out.append(utf8::html_escape(s.reading));
            out.append("</rt></ruby>");
        }
    }
    return out;
}

std::string furigana_to_anki(const std::vector<FuriganaSegment>& segments) {
    std::string out;
    for (size_t i = 0; i < segments.size(); ++i) {
        const auto& s = segments[i];
        if (s.reading.empty()) {
            out.append(s.text);
        } else {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
            out.append(s.text);
            out.push_back('[');
            out.append(s.reading);
            out.push_back(']');
        }
    }
    return out;
}

SentenceResult extract_sentence(std::string_view full_text, size_t byte_offset, size_t match_char_len, const SentenceOptions& opts) {
    if (full_text.empty()) return {};
    size_t safe_byte = std::min(byte_offset, full_text.size());
    size_t char_offset = utf8::char_count(full_text.substr(0, safe_byte));
    auto u32 = utf8::decode(full_text);
    if (char_offset >= u32.size()) return {};

    size_t match_end = std::min(u32.size(), char_offset + std::max<size_t>(1, match_char_len));
    size_t extent = static_cast<size_t>(std::max(10, opts.scan_extent));

    auto is_terminator = [&](char32_t cp) -> bool {
        if (opts.termination_mode == "none") return false;
        if (cp == U'\n' || cp == U'\r') return opts.terminate_at_newlines && opts.termination_mode != "custom-no-newlines";
        if (opts.termination_mode == "newlines") return false;
        return cp == U'。' || cp == U'！' || cp == U'？' || cp == U'!' || cp == U'?' || cp == U'．';
    };

    size_t start = char_offset;
    size_t steps = 0;
    while (start > 0 && steps < extent) {
        char32_t prev = u32[start - 1];
        if (is_terminator(prev) || prev == U'「' || prev == U'『') {
            break;
        }
        --start;
        ++steps;
    }

    size_t end = match_end;
    steps = 0;
    while (end < u32.size() && steps < extent) {
        char32_t cur = u32[end];
        if (cur == U'\n' || cur == U'\r') {
            if (opts.terminate_at_newlines && opts.termination_mode != "custom-no-newlines") break;
        }
        if (cur == U'」' || cur == U'』') break;
        ++end;
        ++steps;
        if (is_terminator(cur)) break;
    }

    // Trim leading/trailing whitespace
    while (start < char_offset && utf8::is_whitespace(u32[start])) ++start;
    while (end > match_end && utf8::is_whitespace(u32[end - 1])) --end;

    SentenceResult res;
    res.text = utf8::encode(std::u32string_view(u32).substr(start, end - start));
    res.offset = char_offset - start;
    return res;
}


std::string expand_iteration_marks(std::string_view text) {
    // JL-compatible expansion of 々, 〻, ゝ, ヽ, ゞ (voiced), ヾ (voiced)
    auto u32 = utf8::decode(text);
    std::u32string out;
    out.reserve(u32.size());
    for (size_t i = 0; i < u32.size(); ++i) {
        char32_t cp = u32[i];
        if ((cp == 0x3005 || cp == 0x303B || cp == 0x309D || cp == 0x30FD) && !out.empty()) {
            out.push_back(out.back());
        } else if ((cp == 0x309E || cp == 0x30FE) && !out.empty()) {
            char32_t voiced = apply_dakuten(out.back(), false);
            out.push_back(voiced != 0 ? voiced : out.back());
        } else {
            out.push_back(cp);
        }
    }
    return utf8::encode(out);
}

std::string normalize_cjk_compatibility(std::string_view text) {
    // JL + Yomitan CJK compatibility square normalization
    static const std::unordered_map<char32_t, std::string_view> compat = {
        {0x337F, "株式会社"}, {0x3300, "アパート"}, {0x3303, "アール"}, {0x3305, "インチ"},
        {0x330D, "カロリー"}, {0x3314, "キロ"}, {0x3315, "キログラム"}, {0x3316, "キロメートル"},
        {0x3318, "グラム"}, {0x3322, "センチ"}, {0x3323, "セント"}, {0x3326, "ドル"},
        {0x3327, "トン"}, {0x332B, "パーセント"}, {0x3336, "ヘクタール"}, {0x333B, "ページ"},
        {0x3349, "ミリ"}, {0x334D, "メートル"}, {0x3351, "リットル"}, {0x3357, "ワット"},
        {0x337B, "平成"}, {0x337C, "昭和"}, {0x337D, "大正"}, {0x337E, "明治"}, {0x32FF, "令和"}
    };
    auto u32 = utf8::decode(text);
    std::string out;
    out.reserve(text.size());
    for (char32_t cp : u32) {
        if (auto it = compat.find(cp); it != compat.end()) out.append(it->second);
        else utf8::append_codepoint(out, cp);
    }
    return out;
}

} // namespace yomi::ja

