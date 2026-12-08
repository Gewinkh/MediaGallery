#pragma once
//  fromChars - std::from_chars fuer float und double auch dort, wo die
//  Standardbibliothek die Gleitkomma-Fassung nicht hat: in Apples libc++ ist sie
//  geloescht, jeder Aufruf bricht den Bau ab. Gleiche Grammatik, gleiches Ende,
//  gleiche Fehler wie das Original, damit Aufrufer den Rest (Einheit) weiterlesen.
//  MG_FROMCHARS_ERSATZ erzwingt den Ersatzweg auch mit Bibliotheksfassung (Pruefung unter Linux).
#include <charconv>
#include <system_error>

#if !defined(__cpp_lib_to_chars) || defined(MG_FROMCHARS_ERSATZ)
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <locale.h>
#include <string>
#if defined(__APPLE__)
#include <xlocale.h>
#endif
#endif

namespace mg {

#if defined(__cpp_lib_to_chars) && !defined(MG_FROMCHARS_ERSATZ)

inline std::from_chars_result fromChars(const char* a, const char* e, double& v) {
    return std::from_chars(a, e, v);
}
inline std::from_chars_result fromChars(const char* a, const char* e, float& v) {
    return std::from_chars(a, e, v);
}

#else

namespace fromchars_detail {

inline bool ziffer(char c) { return c >= '0' && c <= '9'; }
inline bool buchstabe(char c) { return (c | 0x20) >= 'a' && (c | 0x20) <= 'z'; }

inline bool wortOhneFall(const char* p, const char* e, const char* wort) {
    for (; *wort; ++p, ++wort)
        if (p == e || (*p | 0x20) != *wort) return false;
    return true;
}

struct Muster {
    std::ptrdiff_t laenge = 0;      // 0 = kein Anfang, den from_chars liest
    bool sonderwert = false;        // inf/nan: duerfen unendlich bzw. NaN ergeben
    bool mantisseNull = true;       // nur Nullen vor dem Exponenten
};

//  Der laengste Anfang nach chars_format::general: wie strtod, aber ohne
//  Leerraum, ohne `+` vorn und ohne Hex. strtod bekommt danach NUR diesen
//  Anfang, sonst laese es weiter als from_chars.
inline Muster muster(const char* a, const char* e) {
    Muster m;
    const char* p = a;
    if (p < e && *p == '-') ++p;
    if (wortOhneFall(p, e, "inf")) {
        p += 3;
        if (wortOhneFall(p, e, "inity")) p += 5;
        m.laenge = p - a;
        m.sonderwert = true;
        return m;
    }
    if (wortOhneFall(p, e, "nan")) {
        p += 3;
        if (p < e && *p == '(') {
            const char* q = p + 1;
            while (q < e && (ziffer(*q) || buchstabe(*q) || *q == '_')) ++q;
            if (q < e && *q == ')') p = q + 1;
        }
        m.laenge = p - a;
        m.sonderwert = true;
        return m;
    }
    bool ziffern = false;
    for (; p < e && ziffer(*p); ++p) { ziffern = true; m.mantisseNull &= *p == '0'; }
    if (p < e && *p == '.') {
        ++p;
        for (; p < e && ziffer(*p); ++p) { ziffern = true; m.mantisseNull &= *p == '0'; }
    }
    if (!ziffern) return m;
    //  Ein `e` ohne Ziffern dahinter gehoert nicht zur Zahl (`2em` ist 2 und `em`).
    if (p < e && (*p == 'e' || *p == 'E')) {
        const char* q = p + 1;
        if (q < e && (*q == '+' || *q == '-')) ++q;
        if (q < e && ziffer(*q)) {
            while (q < e && ziffer(*q)) ++q;
            p = q;
        }
    }
    m.laenge = p - a;
    return m;
}

//  Unabhaengig vom Gebietsschema des Prozesses: Qt setzt es beim Start auf das
//  des Nutzers, und dort waere das Dezimalzeichen ein Komma.
inline locale_t cGebiet() {
    static const locale_t l = newlocale(LC_NUMERIC_MASK, "C", locale_t(0));
    return l;
}

template <typename T, typename Wandle>
std::from_chars_result lese(const char* a, const char* e, T& v, Wandle wandle) {
    const Muster m = muster(a, e);
    if (m.laenge == 0) return { a, std::errc::invalid_argument };
    const size_t n = size_t(m.laenge);
    char kurz[64];
    std::string lang;
    const char* s = kurz;
    if (n < sizeof kurz) {
        std::memcpy(kurz, a, n);
        kurz[n] = '\0';
    } else {
        lang.assign(a, n);
        s = lang.c_str();
    }
    const T x = wandle(s, nullptr, cGebiet());
    //  Wie libstdc++ und libc++: Ueberlauf und Unterlauf auf null sind ein
    //  Bereichsfehler, der Wert bleibt dann unberuehrt; Subnormale gelten.
    if (!m.sonderwert && (std::isinf(x) || (x == 0 && !m.mantisseNull)))
        return { a + m.laenge, std::errc::result_out_of_range };
    v = x;
    return { a + m.laenge, std::errc() };
}

}  // namespace fromchars_detail

inline std::from_chars_result fromChars(const char* a, const char* e, double& v) {
    return fromchars_detail::lese(a, e, v, &strtod_l);
}
inline std::from_chars_result fromChars(const char* a, const char* e, float& v) {
    //  strtof_l rundet direkt auf float; ueber double gaebe es doppelte Rundung.
    return fromchars_detail::lese(a, e, v, &strtof_l);
}

#endif

}  // namespace mg
