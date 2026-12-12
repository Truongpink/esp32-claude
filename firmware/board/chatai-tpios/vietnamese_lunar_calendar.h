#pragma once

#include <cmath>
#include <cstddef>
#include <cstdio>

namespace chatai_calendar {

struct LunarDate {
    int day;
    int month;
    int year;
    bool leap_month;
};

constexpr double kTimeZone = 7.0;
constexpr double kSynodicMonth = 29.530588853;

inline int JulianDay(int day, int month, int year) {
    const int a = (14 - month) / 12;
    const int y = year + 4800 - a;
    const int m = month + 12 * a - 3;
    if (year > 1582 || (year == 1582 && (month > 10 || (month == 10 && day >= 15)))) {
        return day + (153 * m + 2) / 5 + 365 * y + y / 4 - y / 100 + y / 400 - 32045;
    }
    return day + (153 * m + 2) / 5 + 365 * y + y / 4 - 32083;
}

inline int NewMoonDay(int k) {
    const double t = static_cast<double>(k) / 1236.85;
    const double t2 = t * t;
    const double t3 = t2 * t;
    constexpr double rad = 3.14159265358979323846 / 180.0;
    double jd1 = 2415020.75933 + k * kSynodicMonth + 0.0001178 * t2 - 0.000000155 * t3;
    jd1 += 0.00033 * std::sin((166.56 + 132.87 * t - 0.009173 * t2) * rad);
    const double m = 359.2242 + 29.10535608 * k - 0.0000333 * t2 - 0.00000347 * t3;
    const double mp = 306.0253 + 385.81691806 * k + 0.0107306 * t2 + 0.00001236 * t3;
    const double f = 21.2964 + 390.67050646 * k - 0.0016528 * t2 - 0.00000239 * t3;
    double c1 = (0.1734 - 0.000393 * t) * std::sin(m * rad) + 0.0021 * std::sin(2 * m * rad);
    c1 -= 0.4068 * std::sin(mp * rad) - 0.0161 * std::sin(2 * mp * rad);
    c1 -= 0.0004 * std::sin(3 * mp * rad);
    c1 += 0.0104 * std::sin(2 * f * rad) - 0.0051 * std::sin((m + mp) * rad);
    c1 -= 0.0074 * std::sin((m - mp) * rad) - 0.0004 * std::sin((2 * f + m) * rad);
    c1 -= 0.0004 * std::sin((2 * f - m) * rad) + 0.0006 * std::sin((2 * f + mp) * rad);
    c1 += 0.0010 * std::sin((2 * f - mp) * rad) + 0.0005 * std::sin((2 * mp + m) * rad);
    const double delta_t = t < -11
        ? 0.001 + 0.000839 * t + 0.0002261 * t2 - 0.00000845 * t3 - 0.000000081 * t2 * t2
        : -0.000278 + 0.000265 * t + 0.000262 * t2;
    return static_cast<int>(std::floor(jd1 + c1 - delta_t + 0.5 + kTimeZone / 24.0));
}

inline int SunLongitudeSector(int day_number) {
    constexpr double rad = 3.14159265358979323846 / 180.0;
    const double t = (day_number - 2451545.5 - kTimeZone / 24.0) / 36525.0;
    const double t2 = t * t;
    const double m = 357.52910 + 35999.05030 * t - 0.0001559 * t2 - 0.00000048 * t2 * t;
    const double l0 = 280.46645 + 36000.76983 * t + 0.0003032 * t2;
    const double dl = (1.914600 - 0.004817 * t - 0.000014 * t2) * std::sin(rad * m)
        + (0.019993 - 0.000101 * t) * std::sin(2 * rad * m)
        + 0.000290 * std::sin(3 * rad * m);
    double longitude = std::fmod(l0 + dl, 360.0);
    if (longitude < 0) longitude += 360.0;
    return static_cast<int>(std::floor(longitude / 30.0));
}

inline int LunarMonth11(int year) {
    const int off = JulianDay(31, 12, year) - 2415021;
    const int k = static_cast<int>(std::floor(off / kSynodicMonth));
    int nm = NewMoonDay(k);
    if (SunLongitudeSector(nm) >= 9) nm = NewMoonDay(k - 1);
    return nm;
}

inline int LeapMonthOffset(int a11) {
    const int k = static_cast<int>(std::floor(0.5 + (a11 - 2415021.076998695) / kSynodicMonth));
    int last = 0;
    int i = 1;
    int arc = SunLongitudeSector(NewMoonDay(k + i));
    do {
        last = arc;
        ++i;
        arc = SunLongitudeSector(NewMoonDay(k + i));
    } while (arc != last && i < 14);
    return i - 1;
}

inline LunarDate FromSolarDate(int day, int month, int year) {
    const int day_number = JulianDay(day, month, year);
    const int k = static_cast<int>(std::floor((day_number - 2415021.076998695) / kSynodicMonth));
    int month_start = NewMoonDay(k + 1);
    if (month_start > day_number) month_start = NewMoonDay(k);

    int a11 = LunarMonth11(year);
    int b11 = a11;
    int lunar_year;
    if (a11 >= month_start) {
        lunar_year = year;
        a11 = LunarMonth11(year - 1);
    } else {
        lunar_year = year + 1;
        b11 = LunarMonth11(year + 1);
    }

    const int lunar_day = day_number - month_start + 1;
    const int diff = static_cast<int>(std::floor((month_start - a11) / 29.0));
    int lunar_month = diff + 11;
    bool leap_month = false;
    if (b11 - a11 > 365) {
        const int leap_diff = LeapMonthOffset(a11);
        if (diff >= leap_diff) {
            lunar_month = diff + 10;
            leap_month = (diff == leap_diff);
        }
    }
    if (lunar_month > 12) lunar_month -= 12;
    if (lunar_month >= 11 && diff < 4) --lunar_year;
    return {lunar_day, lunar_month, lunar_year, leap_month};
}

inline const char* Weekday(int weekday) {
    static const char* names[] = {"Chủ nhật", "Thứ Hai", "Thứ Ba", "Thứ Tư",
                                   "Thứ Năm", "Thứ Sáu", "Thứ Bảy"};
    return (weekday >= 0 && weekday <= 6) ? names[weekday] : "";
}

inline void FormatCanChiYear(int year, char* output, std::size_t output_size) {
    static const char* can[] = {"Giáp", "Ất", "Bính", "Đinh", "Mậu", "Kỷ", "Canh", "Tân", "Nhâm", "Quý"};
    static const char* chi[] = {"Tý", "Sửu", "Dần", "Mão", "Thìn", "Tỵ", "Ngọ", "Mùi", "Thân", "Dậu", "Tuất", "Hợi"};
    std::snprintf(output, output_size, "%s %s", can[(year + 6) % 10], chi[(year + 8) % 12]);
}

}  // namespace chatai_calendar
