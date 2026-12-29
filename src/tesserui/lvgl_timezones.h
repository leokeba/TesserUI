// Written by scripts/timezones.py: don't edit.
#pragma once

namespace tesserui {

// A dropdown's options, by their offset to UTC, and the POSIX TZ string of each.
constexpr const char* kTimezoneNames =
    "-11 Pago Pago, Midway\n"
    "-10 Honolulu, Tahiti\n"
    "-10 Adak\n"
    "-9:30 Marquesas\n"
    "-9 Anchorage\n"
    "-9 Gambier\n"
    "-8 Los Angeles, Tijuana\n"
    "-8 Pitcairn\n"
    "-7 Denver\n"
    "-7 Phoenix, Vancouver\n"
    "-6 Chicago\n"
    "-6 Mexico City, Guatemala\n"
    "-6 Easter Island\n"
    "-5 New York, Toronto\n"
    "-5 Bogota, Lima, Jamaica\n"
    "-5 Havana\n"
    "-4 Halifax, Bermuda\n"
    "-4 Caracas, Martinique\n"
    "-4 Santiago\n"
    "-3:30 St John's\n"
    "-3 Sao Paulo, Buenos Aires\n"
    "-3 St Pierre, Miquelon\n"
    "-2 Noronha\n"
    "-1 Azores\n"
    "-1 Cape Verde\n"
    "+0 London, Lisbon, Dublin\n"
    "+0 UTC, Reykjavik, Dakar\n"
    "+1 Paris, Berlin, Madrid\n"
    "+1 Lagos, Algiers, Tunis\n"
    "+2 Athens, Helsinki, Kyiv\n"
    "+2 Johannesburg, Tripoli\n"
    "+2 Cairo\n"
    "+2 Beirut\n"
    "+2 Gaza, Hebron\n"
    "+2 Jerusalem, Tel Aviv\n"
    "+3 Istanbul, Moscow, Nairobi\n"
    "+3:30 Tehran\n"
    "+4 Dubai, Reunion, Tbilisi\n"
    "+4:30 Kabul\n"
    "+5 Karachi, Tashkent\n"
    "+5:30 Delhi, Mumbai, Colombo\n"
    "+5:45 Kathmandu\n"
    "+6 Dhaka, Bishkek\n"
    "+6:30 Yangon\n"
    "+7 Bangkok, Hanoi, Jakarta\n"
    "+8 Beijing, Singapore, Perth\n"
    "+8:45 Eucla\n"
    "+9 Tokyo, Seoul\n"
    "+9:30 Adelaide\n"
    "+9:30 Darwin\n"
    "+10 Sydney, Melbourne\n"
    "+10 Brisbane, Guam\n"
    "+10:30 Lord Howe\n"
    "+11 Noumea, Solomon Islands\n"
    "+11 Norfolk\n"
    "+12 Auckland\n"
    "+12 Fiji, Wallis, Kamchatka\n"
    "+12:45 Chatham\n"
    "+13 Tonga, Samoa\n"
    "+14 Kiritimati";
constexpr const char* const kTimezones[] = {
    "SST11",
    "HST10",
    "HST10HDT,M3.2.0,M11.1.0",
    "<-0930>9:30",
    "AKST9AKDT,M3.2.0,M11.1.0",
    "<-09>9",
    "PST8PDT,M3.2.0,M11.1.0",
    "<-08>8",
    "MST7MDT,M3.2.0,M11.1.0",
    "MST7",
    "CST6CDT,M3.2.0,M11.1.0",
    "CST6",
    "<-06>6<-05>,M9.1.6/22,M4.1.6/22",
    "EST5EDT,M3.2.0,M11.1.0",
    "<-05>5",
    "CST5CDT,M3.2.0/0,M11.1.0/1",
    "AST4ADT,M3.2.0,M11.1.0",
    "<-04>4",
    "<-04>4<-03>,M9.1.6/24,M4.1.6/24",
    "NST3:30NDT,M3.2.0,M11.1.0",
    "<-03>3",
    "<-03>3<-02>,M3.2.0,M11.1.0",
    "<-02>2",
    "<-01>1<+00>,M3.5.0/0,M10.5.0/1",
    "<-01>1",
    "GMT0BST,M3.5.0/1,M10.5.0",
    "GMT0",
    "CET-1CEST,M3.5.0,M10.5.0/3",
    "WAT-1",
    "EET-2EEST,M3.5.0/3,M10.5.0/4",
    "SAST-2",
    "EET-2EEST,M4.5.5/0,M10.5.4/24",
    "EET-2EEST,M3.5.0/0,M10.5.0/0",
    "EET-2EEST,M3.4.4/50,M10.4.4/50",
    "IST-2IDT,M3.4.4/26,M10.5.0",
    "<+03>-3",
    "<+0330>-3:30",
    "<+04>-4",
    "<+0430>-4:30",
    "PKT-5",
    "IST-5:30",
    "<+0545>-5:45",
    "<+06>-6",
    "<+0630>-6:30",
    "<+07>-7",
    "CST-8",
    "<+0845>-8:45",
    "JST-9",
    "ACST-9:30ACDT,M10.1.0,M4.1.0/3",
    "ACST-9:30",
    "AEST-10AEDT,M10.1.0,M4.1.0/3",
    "AEST-10",
    "<+1030>-10:30<+11>-11,M10.1.0,M4.1.0",
    "<+11>-11",
    "<+11>-11<+12>,M10.1.0,M4.1.0/3",
    "NZST-12NZDT,M9.5.0,M4.1.0/3",
    "<+12>-12",
    "<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45",
    "<+13>-13",
    "<+14>-14",
};

}  // namespace tesserui
