#!/usr/bin/env python3
"""Download one driver's car data from the public OpenF1 API and write the CSV format
that `f1tel --source FILE.csv` replays.

    python3 tools/fetch_openf1.py --list --year 2024 --country Australia
    python3 tools/fetch_openf1.py --session-key 9558 --driver 1 --laps 2-8 --out data/session.csv
    python3 tools/fetch_openf1.py --selftest

Notes
  * Standard library only.
  * OpenF1 car data arrives at roughly 4 Hz. f1tel resamples it to 100 Hz, so the
    analysis sees interpolated values between real samples. Brake temperatures are NOT in
    the public data; f1tel models them from the brake pedal and speed.
  * Choose a window that starts at lap 2 or later: the first lap of a race (standing
    start, pit-lane exit) is not representative and OpenF1 sometimes has no start time
    for lap 1.
  * This script talks to a third-party API. Check the OpenF1 terms of use before you
    redistribute anything it returns; this repository does not ship any race data.
"""
import argparse
import csv
import datetime as dt
import json
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

API = "https://api.openf1.org/v1"


def get_json(endpoint, params, retries=5):
    query = "&".join(f"{k}={v}" if k.endswith(("<", ">", ">=", "<=")) else f"{k}={urllib.parse.quote(str(v))}"
                     for k, v in params.items())
    url = f"{API}/{endpoint}?{query}"
    for attempt in range(retries):
        try:
            with urllib.request.urlopen(url, timeout=60) as r:
                return json.loads(r.read().decode("utf-8"))
        except urllib.error.HTTPError as e:
            if e.code in (429, 500, 502, 503) and attempt + 1 < retries:
                time.sleep(2 ** attempt)
                continue
            body = e.read().decode("utf-8", "replace")[:200]
            sys.exit(f"OpenF1 returned HTTP {e.code} for {endpoint}: {body}")
        except urllib.error.URLError as e:
            sys.exit(f"Could not reach OpenF1 ({e.reason}). Check your network connection.")
    sys.exit("OpenF1 kept refusing the request; try again in a minute.")


def parse_time(text):
    """ISO timestamp -> aware datetime. Python 3.7+ fromisoformat is picky, so normalise."""
    text = text.replace("Z", "+00:00")
    d = dt.datetime.fromisoformat(text)
    return d if d.tzinfo else d.replace(tzinfo=dt.timezone.utc)


def api_time(d):
    """OpenF1 filters take naive UTC timestamps."""
    return d.astimezone(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%f")


def build_rows(car_data, laps):
    """car_data: list of OpenF1 car_data dicts. laps: list of OpenF1 lap dicts (may be empty).
    Returns a list of CSV rows (header first)."""
    samples = sorted(((parse_time(c["date"]), c) for c in car_data), key=lambda x: x[0])
    starts = sorted((parse_time(l["date_start"]), int(l["lap_number"])) for l in laps if l.get("date_start"))
    out = [["t_ms", "speed", "rpm", "gear", "throttle", "brake", "drs", "lap"]]
    if not samples:
        return out
    t0 = samples[0][0]
    li = 0
    lap = starts[0][1] if starts else 1
    for when, c in samples:
        while li < len(starts) and starts[li][0] <= when:
            lap = starts[li][1]
            li += 1
        out.append([
            int(round((when - t0).total_seconds() * 1000)),
            c.get("speed", 0), c.get("rpm", 0), c.get("n_gear", 0),
            c.get("throttle", 0), c.get("brake", 0), c.get("drs", 0), lap,
        ])
    return out


def selftest():
    cars = [
        {"date": "2024-03-02T15:00:00.000000+00:00", "speed": 200, "rpm": 10000, "n_gear": 6, "throttle": 100, "brake": 0, "drs": 12},
        {"date": "2024-03-02T15:00:00.250000+00:00", "speed": 210, "rpm": 10400, "n_gear": 6, "throttle": 100, "brake": 0, "drs": 12},
        {"date": "2024-03-02T15:01:30.100000+00:00", "speed": 90, "rpm": 8000, "n_gear": 3, "throttle": 0, "brake": 100, "drs": 0},
    ]
    laps = [
        {"lap_number": 1, "date_start": None},
        {"lap_number": 2, "date_start": "2024-03-02T14:59:55.000000+00:00"},
        {"lap_number": 3, "date_start": "2024-03-02T15:01:30.000000+00:00"},
    ]
    rows = build_rows(cars, laps)
    assert rows[0][0] == "t_ms"
    assert rows[1][0] == 0 and rows[2][0] == 250 and rows[3][0] == 90100, rows
    assert [r[-1] for r in rows[1:]] == [2, 2, 3], rows        # lap numbers follow start times
    assert rows[3][3] == 3 and rows[3][5] == 100               # gear and brake survive
    assert api_time(parse_time("2024-03-02T15:00:00.5+00:00")) == "2024-03-02T15:00:00.500000"
    assert build_rows([], laps) == [rows[0]]
    print("selftest ok")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--list", action="store_true", help="list sessions for --year/--country and exit")
    ap.add_argument("--year", type=int)
    ap.add_argument("--country")
    ap.add_argument("--session-key", type=int)
    ap.add_argument("--driver", type=int, help="car number, e.g. 1, 44, 63")
    ap.add_argument("--laps", default="2-8", help="lap window, e.g. 2-8 (default)")
    ap.add_argument("--out", default="data/session.csv")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()

    if a.selftest:
        return selftest()
    if a.list:
        if not a.year:
            sys.exit("--list needs --year (and optionally --country)")
        params = {"year": a.year}
        if a.country:
            params["country_name"] = a.country
        for s in get_json("sessions", params):
            print(f"{s['session_key']:>6}  {s['session_name']:<16} {s['date_start'][:10]}  {s.get('circuit_short_name', '')}")
        return
    if not a.session_key or not a.driver:
        sys.exit("need --session-key and --driver (use --list to find a session key)")

    try:
        lo, hi = (int(x) for x in a.laps.split("-"))
    except ValueError:
        sys.exit("--laps must look like 2-8")
    laps = get_json("laps", {"session_key": a.session_key, "driver_number": a.driver})
    by_num = {int(l["lap_number"]): l for l in laps if l.get("date_start")}
    if lo not in by_num:
        sys.exit(f"no start time for lap {lo}; available laps: {min(by_num, default='none')}-{max(by_num, default='none')}")
    start = parse_time(by_num[lo]["date_start"])
    end = parse_time(by_num[hi + 1]["date_start"]) if (hi + 1) in by_num else start + dt.timedelta(minutes=(hi - lo + 1) * 2)
    print(f"fetching car data for driver {a.driver}, laps {lo}-{hi} ({(end - start).total_seconds():.0f} s)...", file=sys.stderr)
    car = get_json("car_data", {"session_key": a.session_key, "driver_number": a.driver,
                                "date>": api_time(start), "date<": api_time(end)})
    rows = build_rows(car, [l for l in laps if lo <= int(l["lap_number"]) <= hi + 1])
    if len(rows) < 3:
        sys.exit("OpenF1 returned no car data for that window")
    import os
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "w", newline="") as f:
        csv.writer(f).writerows(rows)
    print(f"wrote {len(rows) - 1} rows to {a.out}", file=sys.stderr)
    print(f"replay it with:  ./build/f1tel --source {a.out} --speed 1", file=sys.stderr)


if __name__ == "__main__":
    main()
