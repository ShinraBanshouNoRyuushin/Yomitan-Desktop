#pragma once
#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_set>
#include <vector>

namespace yomi::romaji {

struct RomajiResult {
    bool is_romaji = false;
    std::string raw_latin;
    std::string hiragana;
    std::string katakana;
    int mora_count = 0;
};

inline std::string hiragana_to_katakana(const std::string& hira) {
    std::string out;
    out.reserve(hira.size());
    size_t i = 0;
    while (i < hira.size()) {
        unsigned char c = static_cast<unsigned char>(hira[i]);
        if (c < 0x80) {
            out.push_back(hira[i++]);
        } else if ((c & 0xE0) == 0xC0 && i + 1 < hira.size()) {
            out.append(hira, i, 2);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < hira.size()) {
            uint32_t cp = ((c & 0x0F) << 12)
                        | ((static_cast<unsigned char>(hira[i + 1]) & 0x3F) << 6)
                        | (static_cast<unsigned char>(hira[i + 2]) & 0x3F);
            if (cp >= 0x3041 && cp <= 0x3096) {
                cp += 0x60;
            }
            out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            i += 3;
        } else {
            out.push_back(hira[i++]);
        }
    }
    return out;
}

inline bool is_english_stopword(const std::string& w) {
    static const std::unordered_set<std::string> kStop = {
        // Common English words that accidentally match Japanese CV/CVN phonotactics
        "the","and","for","are","but","not","you","all","can","had","her","was","one","our","out",
        "day","get","has","him","his","how","man","new","now","old","see","two","way","who","boy",
        "did","its","let","put","say","she","too","use","may","big","run","sun","fun","ten","pen",
        "pan","ban","fan","pin","win","sin","bin","tin","kin","son","ton","won","don","dan","ago",
        "age","ate","ape","ore","due","die","tie","lie","pie","bee","fee","tea","sea","pea","key",
        "hey","pay","bay","hay","lay","ray","joy","toy","guy","buy","why","shy","men","den","fen",
        "hen","ran","tan","van","din","fin","gin","ion","non","mom","dad","pop","top","hop","cop",
        "mop","job","mob","rob","sob","dog","fog","hog","jog","log","dig","fig","gig","pig","rig",
        "wig","bag","gag","lag","nag","rag","sag","tag","wag","bad","fad","lad","mad","pad","sad",
        "bed","fed","led","red","wed","bid","hid","kid","lid","rid","cod","god","nod","pod","rod",
        "sod","bud","cud","dud","mud","bus","cup","pup","sup","sub","tub","hub","pub","rub","bug",
        "dug","hug","jug","lug","mug","pug","rug","tug","gum","hum","mum","sum","bun","gun","nun",
        "pun","cut","gut","hut","jut","nut","rut","name","game","same","came","time","home","come",
        "some","make","take","made","more","here","none","done","gone","bone","tone","zone","mine",
        "fine","line","nine","wine","side","wide","ride","hide","fade","mode","code","node","note",
        "vote","hope","rope","tube","cube","cute","mute","pure","sure","care","dare","bare","rare",
        "fare","ware","mere","were","fire","hire","wire","tire","core","bore","sore","tore","wore",
        "page","cage","rage","sage","wage","huge","base","case","nose","rose","pose","hose","wise",
        "rise","size","date","gate","hate","late","mate","rate","fate","bite","cite","kite","site",
        "save","wave","cave","gave","have","live","give","five","dive","move","love","dove","open",
        "menu","mini","mono","auto","data","demo","beta","meta","java","nano","mega","giga","tera",
        "kilo","hero","zero","echo","info","logo","memo","solo","polo","sofa","soda","cola","yoga",
        "taco","mama","papa","babe","baby","nana","haha","hehe","okay","area","idea","item","icon",
        "copy","redo","undo","zoom","show","next","back","into","onto","upon","also","then","than",
        "this","that","with","from","they","them","been","will","what","when","like","just","know",
        "good","only","over","work","even","want","very","much","need","file","edit","view","help",
        "audio","video","image","photo","media","radio","piano","banjo","tempo","ratio","patio",
        "arena","drama","opera","extra","ultra","super","hyper","cyber","music","movie","comic",
        "novel","story","human","woman","roman","lemon","melon","demon","canon","wagon","bacon",
        "baron","mason","bison","siren","linen","dozen","token","taken","given","seven","eleven",
        "begin","cabin","robin","basin","latin","satin","resin","began","japan","china","india",
        "korea","spain","italy","paris","tokyo","osaka","kyoto","bar","box","app","api","url",
        "uri","css","png","jpg","pdf","zip","exe","dll","cpu","gpu","ram","rom","ssd","hdd",
        "usb","ocr","tts","dpi","fps","rgb","hex","yes","are","our","out","you","his","her",
        "she","him","now","new","two","way","who","how","why","too","use","may","day","say",
        "button","cotton","bottom","common","lesson","person","reason","season","nation","option",
        "action","motion","notion","hidden","sudden","broken","spoken","chosen","happen","kitten",
        "mitten","rotten","gotten","bitten","ribbon","carbon","pardon","garden","modern","screen","share",
        "follow","window","scroll","search","backup","delete","cancel","submit","update","create",
        "remove","rename","select","toggle","enable","format","layout","margin","border","shadow",
        "cursor","hotkey","manual","status","config","dialog","banner","header","footer","toolbar"
    };
    return kStop.count(w) > 0;
}

inline bool is_vowel(char c) {
    return c == 'a' || c == 'i' || c == 'u' || c == 'e' || c == 'o';
}

inline std::string normalize_latin_token(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    size_t i = 0;
    while (i < raw.size()) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c < 0x80) {
            if (std::isalpha(c)) {
                out.push_back(static_cast<char>(std::tolower(c)));
            } else if (c == '\'' || c == '-') {
                out.push_back(static_cast<char>(c));
            } else if (std::isspace(c)) {
                break; // single word
            } else {
                return ""; // unexpected punctuation/digit inside word
            }
            ++i;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < raw.size()) {
            // Handle UTF-8 macron vowels: ā ī ū ē ō (and uppercase Ā Ī Ū Ē Ō)
            uint32_t cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(raw[i + 1]) & 0x3F);
            if (cp == 0x0100 || cp == 0x0101) out += "aa";
            else if (cp == 0x012A || cp == 0x012B) out += "ii";
            else if (cp == 0x016A || cp == 0x016B) out += "uu";
            else if (cp == 0x0112 || cp == 0x0113) out += "ee";
            else if (cp == 0x014C || cp == 0x014D) out += "ou";
            else return "";
            i += 2;
        } else {
            return "";
        }
    }
    return out;
}

// Strict Japanese Hepburn + Kunrei-shiki + Nihon-shiki moraic parser & converter.
// Rejects any non-Japanese consonant cluster, invalid final consonant, or English stopword.
inline RomajiResult detect_and_convert(const std::string& raw_token) {
    RomajiResult res;
    std::string w = normalize_latin_token(raw_token);
    // Strip leading/trailing hyphens or apostrophes
    while (!w.empty() && (w.front() == '-' || w.front() == '\'')) w.erase(w.begin());
    while (!w.empty() && (w.back() == '-' || w.back() == '\'')) w.pop_back();

    // Must be 3..28 letters and contain at least one vowel
    if (w.size() < 3 || w.size() > 28) return res;
    if (is_english_stopword(w)) return res;

    // Immediate rejection of non-Japanese Romaji letters
    for (char c : w) {
        if (c == 'l' || c == 'q' || c == 'v' || c == 'x') return res;
    }

    struct MoraEntry { const char* roma; const char* hira; };
    static const MoraEntry kTable3[] = {
        {"kya","きゃ"},{"kyu","きゅ"},{"kyo","きょ"},
        {"sha","しゃ"},{"shu","しゅ"},{"sho","しょ"},{"shi","し"},
        {"sya","しゃ"},{"syu","しゅ"},{"syo","しょ"},
        {"cha","ちゃ"},{"chu","ちゅ"},{"cho","ちょ"},{"chi","ち"},
        {"tya","ちゃ"},{"tyu","ちゅ"},{"tyo","ちょ"},{"tsu","つ"},
        {"nya","にゃ"},{"nyu","にゅ"},{"nyo","にょ"},
        {"hya","ひゃ"},{"hyu","ひゅ"},{"hyo","ひょ"},
        {"mya","みゃ"},{"myu","みゅ"},{"myo","みょ"},
        {"rya","りゃ"},{"ryu","りゅ"},{"ryo","りょ"},
        {"gya","ぎゃ"},{"gyu","ぎゅ"},{"gyo","ぎょ"},
        {"jya","じゃ"},{"jyu","じゅ"},{"jyo","じょ"},
        {"zya","じゃ"},{"zyu","じゅ"},{"zyo","じょ"},
        {"dya","ぢゃ"},{"dyu","ぢゅ"},{"dyo","ぢょ"},
        {"bya","びゃ"},{"byu","びゅ"},{"byo","びょ"},
        {"pya","ぴゃ"},{"pyu","ぴゅ"},{"pyo","ぴょ"},
        {"dzu","づ"}
    };
    static const MoraEntry kTable2[] = {
        {"ka","か"},{"ki","き"},{"ku","く"},{"ke","け"},{"ko","こ"},
        {"sa","さ"},{"si","し"},{"su","す"},{"se","せ"},{"so","そ"},
        {"ta","た"},{"ti","ち"},{"tu","つ"},{"te","て"},{"to","と"},
        {"na","な"},{"ni","に"},{"nu","ぬ"},{"ne","ね"},{"no","の"},
        {"ha","は"},{"hi","ひ"},{"hu","ふ"},{"fu","ふ"},{"he","へ"},{"ho","ほ"},
        {"ma","ま"},{"mi","み"},{"mu","む"},{"me","め"},{"mo","も"},
        {"ya","や"},{"yu","ゆ"},{"yo","よ"},
        {"ra","ら"},{"ri","り"},{"ru","る"},{"re","れ"},{"ro","ろ"},
        {"wa","わ"},{"wi","ゐ"},{"we","ゑ"},{"wo","を"},
        {"ga","が"},{"gi","ぎ"},{"gu","ぐ"},{"ge","げ"},{"go","ご"},
        {"za","ざ"},{"zi","じ"},{"ji","じ"},{"zu","ず"},{"ze","ぜ"},{"zo","ぞ"},
        {"ja","じゃ"},{"ju","じゅ"},{"jo","じょ"},
        {"da","だ"},{"di","ぢ"},{"du","づ"},{"de","で"},{"do","ど"},
        {"ba","ば"},{"bi","び"},{"bu","ぶ"},{"be","べ"},{"bo","ぼ"},
        {"pa","ぱ"},{"pi","ぴ"},{"pu","ぷ"},{"pe","ぺ"},{"po","ぽ"}
    };
    static const MoraEntry kTable1[] = {
        {"a","あ"},{"i","い"},{"u","う"},{"e","え"},{"o","お"}
    };

    std::string hira;
    int morae = 0;
    size_t i = 0;
    while (i < w.size()) {
        if (w[i] == '-' || w[i] == '\'') {
            ++i;
            continue;
        }

        // Sokuon (っ): tch -> っち, or doubled consonant kk/ss/tt/pp/gg/zz/dd/bb/cc(h)
        if (i + 2 < w.size() && w[i] == 't' && w[i + 1] == 'c' && w[i + 2] == 'h') {
            hira += "っ";
            ++morae;
            ++i;
            continue;
        }
        if (i + 1 < w.size() && w[i] == w[i + 1] && !is_vowel(w[i]) && w[i] != 'n' && w[i] != 'm' && w[i] != 'y' && w[i] != 'w') {
            hira += "っ";
            ++morae;
            ++i;
            continue;
        }

        // 3-char mora
        bool matched = false;
        if (i + 3 <= w.size()) {
            for (const auto& e : kTable3) {
                if (w.compare(i, 3, e.roma) == 0) {
                    hira += e.hira;
                    ++morae;
                    i += 3;
                    matched = true;
                    break;
                }
            }
            if (matched) continue;
        }

        // 2-char mora
        if (i + 2 <= w.size()) {
            for (const auto& e : kTable2) {
                if (w.compare(i, 2, e.roma) == 0) {
                    hira += e.hira;
                    ++morae;
                    i += 2;
                    matched = true;
                    break;
                }
            }
            if (matched) continue;
        }

        // Syllabic 'n' (handles konnichiwa -> こんにちわ, minna -> みんな, kinn -> きん, shimbun -> しんぶん)
        if (w[i] == 'n') {
            if (i + 1 < w.size() && w[i + 1] == 'n') {
                hira += "ん";
                ++morae;
                if (i + 2 < w.size() && (is_vowel(w[i + 2]) || w[i + 2] == 'y')) {
                    i += 1; // Leave second 'n' for na/ni/nu/ne/no/nya!
                } else {
                    i += 2; // Explicit doubled 'nn' before consonant or end-of-word
                }
                continue;
            }
            if (i + 1 == w.size() || w[i + 1] == '\'' || (!is_vowel(w[i + 1]) && w[i + 1] != 'y')) {
                hira += "ん";
                ++morae;
                ++i;
                if (i < w.size() && w[i] == '\'') ++i;
                continue;
            }
        }
        if (w[i] == 'm' && i + 1 < w.size() && (w[i + 1] == 'b' || w[i + 1] == 'p' || w[i + 1] == 'm')) {
            hira += "ん";
            ++morae;
            ++i;
            continue;
        }

        // 1-char vowel mora
        for (const auto& e : kTable1) {
            if (w[i] == e.roma[0]) {
                hira += e.hira;
                ++morae;
                ++i;
                matched = true;
                break;
            }
        }
        if (matched) continue;

        // Failed strict Japanese phonotactics -> NOT Romaji!
        return res;
    }

    if (morae < 2 || hira.empty()) return res;

    res.is_romaji = true;
    res.raw_latin = w;
    res.hiragana = hira;
    res.katakana = hiragana_to_katakana(hira);
    res.mora_count = morae;
    return res;
}

// Extracts the Latin word at or near a cursor offset inside an OCR line and checks strict Romaji.
inline RomajiResult extract_romaji_word_from_line(const std::string& line, size_t byte_hint = 0) {
    if (line.empty()) return {};
    // Collect all contiguous ASCII/Latin tokens and prefer the one closest to byte_hint
    struct Tok { size_t start; size_t len; std::string text; };
    std::vector<Tok> toks;
    size_t i = 0;
    while (i < line.size()) {
        unsigned char c = static_cast<unsigned char>(line[i]);
        if (std::isalpha(c) || (c == 0xC4 || c == 0xC5)) {
            size_t st = i;
            while (i < line.size()) {
                unsigned char ch = static_cast<unsigned char>(line[i]);
                if (std::isalpha(ch) || ch == '\'' || ch == '-') {
                    ++i;
                } else if ((ch == 0xC4 || ch == 0xC5) && i + 1 < line.size()) {
                    i += 2;
                } else {
                    break;
                }
            }
            toks.push_back({st, i - st, line.substr(st, i - st)});
        } else {
            ++i;
        }
    }
    if (toks.empty()) return {};
    std::sort(toks.begin(), toks.end(), [&](const Tok& a, const Tok& b) {
        size_t da = (byte_hint >= a.start && byte_hint <= a.start + a.len) ? 0
                    : (byte_hint < a.start ? a.start - byte_hint : byte_hint - (a.start + a.len));
        size_t db = (byte_hint >= b.start && byte_hint <= b.start + b.len) ? 0
                    : (byte_hint < b.start ? b.start - byte_hint : byte_hint - (b.start + b.len));
        return da < db;
    });
    for (const auto& t : toks) {
        auto r = detect_and_convert(t.text);
        if (r.is_romaji) return r;
    }
    return {};
}

} // namespace yomi::romaji
