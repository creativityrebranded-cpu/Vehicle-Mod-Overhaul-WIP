#pragma once
// A line-stroke font for the map route editor (2026-10-29: text fields in the star map movie drew boxes; the movie's
// $MAIN_Font_Bold holds only the glyphs of its own static text). Each glyph is polylines on a 4 x 6 grid (x right, y down),
// drawn with the same Graphics calls as the routes, so it always shows. Upper case only (lower case is drawn upper case,
// as the map's own labels are). Pure: tests/strokefont_test.cpp.
#include <cctype>
#include <string>
#include <vector>

namespace strokefont {
// Polylines as two-digit points "xy", separated by spaces; '|' starts a new polyline.
inline const char* Glyph(char c)
{
    switch (std::toupper(static_cast<unsigned char>(c))) {
    case 'A': return "06 02 20 42 46|03 43";
    case 'B': return "06 00 30 41 42 33 03|33 44 45 36 06";
    case 'C': return "41 30 10 01 05 16 36 45";
    case 'D': return "00 20 42 44 26 06 00";
    case 'E': return "40 00 06 46|03 33";
    case 'F': return "40 00 06|03 33";
    case 'G': return "41 30 10 01 05 16 36 45 43 23";
    case 'H': return "00 06|40 46|03 43";
    case 'I': return "10 30|20 26|16 36";
    case 'J': return "40 45 36 16 05";
    case 'K': return "00 06|40 03 46";
    case 'L': return "00 06 46";
    case 'M': return "06 00 23 40 46";
    case 'N': return "06 00 46 40";
    case 'O': return "10 30 41 45 36 16 05 01 10";
    case 'P': return "06 00 30 41 42 33 03";
    case 'Q': return "10 30 41 45 36 16 05 01 10|24 46";
    case 'R': return "06 00 30 41 42 33 03|23 46";
    case 'S': return "41 30 10 01 02 13 33 44 45 36 16 05";
    case 'T': return "00 40|20 26";
    case 'U': return "00 05 16 36 45 40";
    case 'V': return "00 26 40";
    case 'W': return "00 16 23 36 40";
    case 'X': return "00 46|40 06";
    case 'Y': return "00 23 40|23 26";
    case 'Z': return "00 40 06 46";
    case '0': return "10 30 41 45 36 16 05 01 10|05 41";
    case '1': return "11 20 26|16 36";
    case '2': return "01 10 30 41 42 06 46";
    case '3': return "01 10 30 41 42 33 13|33 44 45 36 16 05";
    case '4': return "30 04 44|30 36";
    case '5': return "40 00 03 33 44 45 36 06";
    case '6': return "41 30 10 01 05 16 36 45 44 33 03";
    case '7': return "00 40 16";
    case '8': return "13 02 01 10 30 41 42 33 13 04 05 16 36 45 44 33";
    case '9': return "43 13 02 01 10 30 41 45 36 06";
    case '.': return "25 26";
    case ',': return "25 16";
    case ':': return "21 22|25 26";
    case ';': return "21 22|25 16";
    case '-': return "13 33";
    case '+': return "03 43|21 25";
    case '/': return "06 40";
    case '(': return "30 21 25 36";
    case ')': return "10 21 25 16";
    case '[': return "30 20 26 36";
    case ']': return "10 20 26 16";
    case '<': return "31 03 35";
    case '>': return "11 33 15";
    case '=': return "02 42|04 44";
    case '%': return "06 40|00 01|45 46";
    case '\'': return "20 21";
    case '"': return "10 11|30 31";
    case '_': return "06 46";
    case '|': return "20 26";  // 2026-12-27: the traffic summary writes both
    case '~': return "03 12 33 42";
    case '?': return "01 10 30 41 42 23 24|25 26";
    case '!': return "20 24|25 26";
    case '#': return "11 15|31 35|02 42|04 44";
    case '&': return "13 33|22 24";
    case '*': return "11 35|31 15|03 43";
    case '@': return "33 22 23 34 44 41 30 10 01 05 16 36";
    default: return "";  // space and anything unknown: a gap
    }
}
// 2026-12-27 (the accepted design uses Consolas): curved bowls, and the A stands as tall as its neighbours.
// The Future face (2026-11-11, user: "change font ... make it something more futuristic and nice"): squared letters with
// cut corners, straight sides and open counters, on a half-unit grid of 8 x 12 (hex digits 0-9, a-c), drawn in the same
// 4 x 6 cell as Classic. Characters it does not define fall back to the Classic glyph. The F7 editor draws this face.
inline const char* FutureGlyph(char c)
{
    switch (std::toupper(static_cast<unsigned char>(c))) {
    case 'A': return "0c 04 12 30 50 72 84 8c|07 87";
    case 'B': return "0c 00 50 71 82 83 74 56 06|56 77 88 89 7b 5c 0c";
    case 'C': return "81 60 30 11 03 09 1b 3c 6c 8b";
    case 'D': return "00 40 71 83 89 7b 4c 0c 00";
    case 'E': return "80 00 0c 8c|06 56";
    case 'F': return "80 00 0c|06 56";
    case 'G': return "81 60 30 11 03 09 1b 3c 6c 8a 87 47";
    case 'H': return "00 0c|80 8c|06 86";
    case 'I': return "20 60|40 4c|2c 6c";
    case 'J': return "80 89 7b 5c 3c 1b 09";
    case 'K': return "00 0c|06 36 80|36 8c";
    case 'L': return "00 0c 8c";
    case 'M': return "0c 00 20 46 60 80 8c";
    case 'N': return "0c 00 20 8c 80";
    case 'O': return "30 50 71 83 89 7b 5c 3c 1b 09 03 11 30";
    case 'P': return "0c 00 50 71 82 84 75 56 06";
    case 'Q': return "30 50 71 83 89 7b 5c 3c 1b 09 03 11 30|59 8c";
    case 'R': return "0c 00 50 71 82 84 75 56 06|46 8c";
    case 'S': return "81 60 30 11 02 04 15 36 56 77 88 8a 7b 5c 2c 0a";
    case 'T': return "00 80|40 4c";
    case 'U': return "00 09 1b 3c 5c 7b 89 80";
    case 'V': return "00 06 4c 86 80";
    case 'W': return "00 0c 2c 46 6c 8c 80";
    case 'X': return "00 8c|80 0c";
    case 'Y': return "00 04 46 84 80|46 4c";
    case 'Z': return "00 80 0c 8c";
    case '0': return "30 50 71 83 89 7b 5c 3c 1b 09 03 11 30|28 64";
    case '1': return "22 40 4c|2c 6c";
    case '2': return "02 11 30 50 71 82 83 75 08 0c 8c";
    case '3': return "01 20 50 71 82 83 74 56 26|56 77 88 8a 7b 5c 2c 0b";
    case '4': return "00 06 86|64 6c";
    case '5': return "80 00 05 56 77 88 89 7b 5c 2c 0b";
    case '6': return "71 50 30 11 03 09 1b 3c 5c 7b 89 88 77 56 26 07";
    case '7': return "00 80 82 3c";
    case '8': return "30 50 71 82 83 74 56 36 14 03 02 11 30|36 17 08 09 1b 3c 5c 7b 89 88 77 56";
    case '9': return "85 66 36 15 04 03 11 30 50 71 83 89 7b 5c 3c 1b";
    default: return "";
    }
}
enum class Face { Classic, Future };
struct Point { double x, y; };
using Polyline = std::vector<Point>;
constexpr double kAdvanceClassic = 5.5;  // grid units per character, Classic
constexpr double kAdvanceFuture = 6.0;   // Future: the same 4-unit letter with a 2-unit gap, so letters never touch
constexpr double kAdvance = kAdvanceFuture;  // the default face's advance (Fit, and the editor's TextWidth)
constexpr double kHeight = 6.0;
inline double Advance(Face face) { return face == Face::Classic ? kAdvanceClassic : kAdvanceFuture; }
// One coordinate of a glyph point in grid units: Classic digits are whole units, Future hex digits are half units.
inline double Coord(char c, bool half) { const int v = c >= 'a' ? c - 'a' + 10 : c - '0'; return half ? v * 0.5 : double(v); }
// The polylines of `text` with its top-left at (x, y), `unit` pixels per grid unit, at most `maxChars` characters.
inline std::vector<Polyline> Layout(const std::string& text, double x, double y, double unit, std::size_t maxChars = std::string::npos, Face face = Face::Future)
{
    std::vector<Polyline> out;
    const double advance = Advance(face);
    std::size_t i = 0;
    for (const char c : text) {
        if (i >= maxChars) break;
        const char* future = face == Face::Future ? FutureGlyph(c) : "";
        const bool half = *future != 0;
        const char* g = half ? future : Glyph(c);
        Polyline line;
        for (const char* p = g; *p;) {
            if (*p == '|') { if (!line.empty()) out.push_back(line); line.clear(); ++p; continue; }
            if (*p == ' ') { ++p; continue; }
            if (!p[1]) break;
            line.push_back({ x + (i * advance + Coord(p[0], half)) * unit, y + Coord(p[1], half) * unit });
            p += 2;
        }
        if (!line.empty()) out.push_back(line);
        ++i;
    }
    return out;
}
inline std::size_t Fit(double width, double unit, Face face = Face::Future) { return unit > 0 ? std::size_t(width / (Advance(face) * unit)) : 0; }
// Word wrap into lines of at most `chars` characters (a word longer than a line is cut).
inline std::vector<std::string> Wrap(const std::string& text, std::size_t chars)
{
    std::vector<std::string> lines;
    if (!chars) return lines;
    std::string line, word;
    auto flush = [&] {
        while (word.size() > chars) { if (!line.empty()) { lines.push_back(line); line.clear(); } lines.push_back(word.substr(0, chars)); word.erase(0, chars); }
        if (word.empty()) return;
        if (line.empty()) line = word;
        else if (line.size() + 1 + word.size() <= chars) line += " " + word;
        else { lines.push_back(line); line = word; }
        word.clear();
    };
    for (const char c : text) { if (c == ' ') flush(); else word.push_back(c); }
    flush();
    if (!line.empty()) lines.push_back(line);
    return lines;
}
}
