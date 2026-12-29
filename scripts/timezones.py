#!/usr/bin/env python3
"""Writes src/tesserui/lvgl_timezones.h: the time zones a screen offers.

    uv run --with tzdata python scripts/timezones.py

The web has the browser's zones; a microcontroller has none. Zones with the
same offsets and rules are one choice, named after a few of its cities, west
to east. Run again with a newer tzdata when a country changes its clocks.
"""
import re
import sys
from importlib import resources
from pathlib import Path

# The first city names the rule (its IANA zone); the others are only shown.
ZONES = [
    ("Pacific/Pago_Pago", "Pago Pago, Midway"),
    ("Pacific/Honolulu", "Honolulu, Tahiti"),
    ("America/Adak", "Adak"),
    ("Pacific/Marquesas", "Marquesas"),
    ("America/Anchorage", "Anchorage"),
    ("Pacific/Gambier", "Gambier"),
    ("America/Los_Angeles", "Los Angeles, Tijuana"),
    ("Pacific/Pitcairn", "Pitcairn"),
    ("America/Denver", "Denver"),
    ("America/Phoenix", "Phoenix, Vancouver"),
    ("America/Chicago", "Chicago"),
    ("America/Mexico_City", "Mexico City, Guatemala"),
    ("Pacific/Easter", "Easter Island"),
    ("America/New_York", "New York, Toronto"),
    ("America/Bogota", "Bogota, Lima, Jamaica"),
    ("America/Havana", "Havana"),
    ("America/Halifax", "Halifax, Bermuda"),
    ("America/Caracas", "Caracas, Martinique"),
    ("America/Santiago", "Santiago"),
    ("America/St_Johns", "St John's"),
    ("America/Sao_Paulo", "Sao Paulo, Buenos Aires"),
    ("America/Miquelon", "St Pierre, Miquelon"),
    ("America/Noronha", "Noronha"),
    ("Atlantic/Azores", "Azores"),
    ("Atlantic/Cape_Verde", "Cape Verde"),
    ("Europe/London", "London, Lisbon, Dublin"),
    ("Africa/Abidjan", "UTC, Reykjavik, Dakar"),
    ("Europe/Paris", "Paris, Berlin, Madrid"),
    ("Africa/Lagos", "Lagos, Algiers, Tunis"),
    ("Europe/Athens", "Athens, Helsinki, Kyiv"),
    ("Africa/Johannesburg", "Johannesburg, Tripoli"),
    ("Africa/Cairo", "Cairo"),
    ("Asia/Beirut", "Beirut"),
    ("Asia/Gaza", "Gaza, Hebron"),
    ("Asia/Jerusalem", "Jerusalem, Tel Aviv"),
    ("Europe/Istanbul", "Istanbul, Moscow, Nairobi"),
    ("Asia/Tehran", "Tehran"),
    ("Asia/Dubai", "Dubai, Reunion, Tbilisi"),
    ("Asia/Kabul", "Kabul"),
    ("Asia/Karachi", "Karachi, Tashkent"),
    ("Asia/Kolkata", "Delhi, Mumbai, Colombo"),
    ("Asia/Kathmandu", "Kathmandu"),
    ("Asia/Dhaka", "Dhaka, Bishkek"),
    ("Asia/Yangon", "Yangon"),
    ("Asia/Bangkok", "Bangkok, Hanoi, Jakarta"),
    ("Asia/Shanghai", "Beijing, Singapore, Perth"),
    ("Australia/Eucla", "Eucla"),
    ("Asia/Tokyo", "Tokyo, Seoul"),
    ("Australia/Adelaide", "Adelaide"),
    ("Australia/Darwin", "Darwin"),
    ("Australia/Sydney", "Sydney, Melbourne"),
    ("Australia/Brisbane", "Brisbane, Guam"),
    ("Australia/Lord_Howe", "Lord Howe"),
    ("Pacific/Noumea", "Noumea, Solomon Islands"),
    ("Pacific/Norfolk", "Norfolk"),
    ("Pacific/Auckland", "Auckland"),
    ("Pacific/Fiji", "Fiji, Wallis, Kamchatka"),
    ("Pacific/Chatham", "Chatham"),
    ("Pacific/Tongatapu", "Tonga, Samoa"),
    ("Pacific/Kiritimati", "Kiritimati"),
]
# Left out: a change before midnight ("/-1"), which newlib's tzset() can't
# read, and two whose rule is another's written differently, or no city's.
SKIPPED = {"America/Nuuk", "Antarctica/Troll", "Europe/Dublin"}


def posix(zone):
    data = resources.files("tzdata").joinpath("zoneinfo/" + zone).read_bytes()
    return data.rstrip(b"\n").rsplit(b"\n", 1)[1].decode()


def rules(tz):
    """Without the zones' names: what two zones have in common."""
    return re.sub(r"<[^>]*>|[A-Za-z]{3,}", "", tz)


def offset(tz):
    sign, h, m = re.match(r"([-+]?)(\d+):?(\d*)", rules(tz)).groups()
    return (1 if sign == "-" else -1) * (int(h) * 60 + int(m or 0))


def main():
    rows = [(offset(posix(z)), posix(z), cities) for z, cities in ZONES]
    seen = {}
    for (z, _), (_, tz, _) in zip(ZONES, rows):
        if rules(tz) in seen:
            sys.exit(f"{z} and {seen[rules(tz)]} have the same rules: keep one")
        seen[rules(tz)] = z
    known = set(seen) | {rules(posix(z)) for z in SKIPPED}
    for z in resources.files("tzdata").joinpath("zones").read_text().split():
        if "/" in z and not z.startswith("Etc/") and rules(posix(z)) not in known:
            sys.exit(f"{z} ({posix(z)}) isn't offered: add it to ZONES or SKIPPED")
    rows.sort(key=lambda r: r[0])

    def label(minutes, cities):
        h, m = divmod(abs(minutes), 60)
        return f"{'-' if minutes < 0 else '+'}{h}{f':{m:02}' if m else ''} {cities}"

    out = ["// Written by scripts/timezones.py: don't edit.",
           "#pragma once", "", "namespace tesserui {", "",
           "// A dropdown's options, by their offset to UTC, and the POSIX TZ string of each.",
           "constexpr const char* kTimezoneNames ="]
    out += [f'    "{label(o, c)}{"" if i == len(rows) - 1 else chr(92) + "n"}"' for i, (o, _, c) in enumerate(rows)]
    out[-1] += ";"
    out += ["constexpr const char* const kTimezones[] = {"]
    out += [f'    "{tz}",' for _, tz, _ in rows]
    out += ["};", "", "}  // namespace tesserui", ""]
    path = Path(__file__).resolve().parent.parent / "src/tesserui/lvgl_timezones.h"
    path.write_text("\n".join(out))
    print(f"{len(rows)} zones, {sum(len(tz) + 1 + 4 + len(label(o, c)) + 1 for o, tz, c in rows)} bytes")


main()
