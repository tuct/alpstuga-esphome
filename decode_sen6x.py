"""Decode a Saleae Logic 2 I2C export (TSV/CSV) of MG24 <-> SEN63C traffic.

Usage: python decode_sen6x.py i2c_start.txt
"""
import csv
import sys

ADDR = "0x6B"


def crc8(data: bytes) -> int:
    crc = 0xFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc << 1) ^ 0x31) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc


def words(payload):
    """Split byte list into 16-bit words, verifying the CRC after each pair."""
    out, bad = [], []
    for i in range(0, len(payload) - 2, 3):
        hi, lo, c = payload[i:i + 3]
        out.append((hi << 8) | lo)
        if crc8(bytes([hi, lo])) != c:
            bad.append(i // 3)
    return out, bad


def s16(v):
    return v - 0x10000 if v & 0x8000 else v


def fmt_meas(w, sen66=False):
    """Read measured values: SEN63C 0x0471 (7 words) or SEN66 0x0300 (9 words)."""
    names = ["PM1", "PM2.5", "PM4", "PM10"]
    parts = [f"{n}={w[i] / 10:.1f}" for i, n in enumerate(names) if i < len(w)]
    if len(w) >= 6:
        parts += [f"RH={s16(w[4]) / 100:.2f}%", f"T={s16(w[5]) / 200:.3f}C"]
    if sen66 and len(w) >= 9:
        idx = lambda v: "n/a" if v == 0x7FFF else f"{s16(v) / 10:.0f}"  # noqa: E731
        parts += [f"VOC={idx(w[6])}", f"NOx={idx(w[7])}",
                  "CO2=n/a" if w[8] == 0xFFFF else f"CO2={w[8]}ppm"]
    elif not sen66 and len(w) >= 7:
        parts += ["CO2=n/a" if w[6] == 0x7FFF else f"CO2={s16(w[6])}ppm"]
    return " ".join(parts)


COMMANDS = {
    0xD304: "device reset",
    0x0021: "start continuous measurement",
    0x0104: "stop measurement",
    0x0471: "read measured values (SEN63C)",
    0x0300: "read measured values (SEN66)",
    0xD014: "get product name",
    0x6707: "perform forced CO2 recalibration",
    0x6711: "CO2 automatic self-calibration",
    0x6754: "CO2 sensor factory reset",
    0x0202: "get data ready",
    0x60B2: "set temperature offset (STAR)",
    0x6100: "set temperature acceleration",
    0x5607: "start fan cleaning",
    0x60D0: "VOC algorithm tuning",
    0x60E1: "NOx algorithm tuning",
    0x6181: "VOC algorithm state",
    0x6720: "ambient pressure",
    0x6736: "sensor altitude",
}


def load(path):
    with open(path, newline="") as f:
        sample = f.read(2048)
        f.seek(0)
        delim = "\t" if "\t" in sample else ","
        rows = list(csv.DictReader(f, delimiter=delim))
    txns, cur = [], None
    for r in rows:
        typ = r["type"]
        if typ == "start":
            cur = {"t": float(r["start_time"]), "addr": None, "read": None, "data": [], "nack": False}
        elif typ == "address" and cur is not None:
            cur["addr"] = r["address"]
            cur["read"] = r["read"].lower() == "true"
            cur["nack"] = r["ack"].lower() != "true"
        elif typ == "data" and cur is not None:
            cur["data"].append(int(r["data"], 16))
        elif typ == "stop" and cur is not None:
            txns.append(cur)
            cur = None
    return txns


def main(path):
    last_cmd = None
    for t in load(path):
        ts = f"{t['t']:10.4f}s"
        if t["addr"] != ADDR:
            print(f"{ts}  other addr {t['addr']} {'R' if t['read'] else 'W'} {bytes(t['data']).hex(' ')}")
            continue
        if t["nack"]:
            print(f"{ts}  address NACK")
            continue
        d = t["data"]
        if not t["read"]:
            cmd = (d[0] << 8) | d[1]
            last_cmd = cmd
            name = COMMANDS.get(cmd, "UNKNOWN")
            line = f"{ts}  W 0x{cmd:04X} {name}"
            if len(d) > 2:
                w, bad = words(d[2:])
                if cmd == 0x60B2 and len(w) == 4:
                    line += (f"  offset={s16(w[0]) / 200:+.3f}C slope={s16(w[1]) / 10000:+.4f}"
                             f" tau={w[2]}s slot={w[3]}")
                elif cmd == 0x6100 and len(w) == 4:
                    line += f"  K={w[0] / 10} P={w[1] / 10} T1={w[2] / 10} T2={w[3] / 10}"
                else:
                    line += "  words=" + " ".join(f"{x:04X}" for x in w)
                if bad:
                    line += f"  CRC ERROR in word(s) {bad}"
            print(line)
        else:
            w, bad = words(d)
            line = f"{ts}  R ({COMMANDS.get(last_cmd, hex(last_cmd or 0))})  "
            if last_cmd in (0x0471, 0x0300):
                line += fmt_meas(w, sen66=last_cmd == 0x0300)
            elif last_cmd == 0x6707 and w:
                line += "FRC failed" if w[0] == 0xFFFF else f"FRC correction={w[0] - 0x8000}ppm"
            else:
                line += " ".join(f"{x:04X}" for x in w)
            if bad:
                line += f"  CRC ERROR in word(s) {bad}"
            print(line)


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "i2c_start.txt")
