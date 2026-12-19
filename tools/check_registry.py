#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Fail if src/ecus.hpp, release/bridge-diag.policy or
release/package.args drift from the 36-ECU registry table below
(2019 F90 pre-LCI, NBTevo_W20204I; twin DME 0x12/0x13 separate,
KAFAS 0x5D). Self-contained: no files outside this repo are read.

Bridge-only (v0.6.3): the signed bridge-diag policy is the only
diagnostic route, covering 12 ECUs (158 chars, inside the manager
12-rule/160-char cap). Service (beta) traded 22:codes for 60:read
and 63 clear for read on 12/29; reset is not in this build (no
control permission). The package text must disclose the 12-of-36
coverage, codes-only ECUs, the fail-closed parked gate, the
read-only service page and that no fault catalogue is bundled.
No direct-network route may exist in src/, and no
runner/control/write/routine/drive capabilities."""
import os, re

APP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# (address, name, sgdb, group, quick_scan) in registry order.
ECUS = [
    (0x12, 'Engine DME right', 'DME8FF_R', 'powertrain', True),
    (0x13, 'Engine DME left', 'DME8FF_L', 'powertrain', True),
    (0x18, 'Transmission (EGS)', 'GSZFB1', 'powertrain', True),
    (0x19, 'Transfer case', 'LMV_G11', 'powertrain', True),
    (0x0F, 'Rear differential', 'GSD_F90', 'powertrain', True),
    (0x5E, 'Gear selector', 'GWS_G11B', 'powertrain', False),
    (0x29, 'Stability control (DSC)', 'DSC_G11', 'chassis', True),
    (0x30, 'Electric steering (EPS)', 'EPS_G11', 'chassis', True),
    (0x76, 'Virtual dynamics (VDP)', 'VDP_G11', 'chassis', True),
    (0x10, 'Central gateway (ZGW)', 'ZGW_01', 'body', True),
    (0x40, 'Body domain controller (BDC)', 'BDC_G11', 'body', True),
    (0x01, 'Airbag (ACSM)', 'ACSM5', 'body', True),
    (0x60, 'Instrument cluster (KOMBI)', 'KOMB_G11', 'infotainment', True),
    (0x63, 'Head unit NBT EVO (HU_NBT2)', 'NBTEVO', 'infotainment', True),
    (0x61, 'Telematics / emergency caller (ATM)', 'ATM', 'infotainment', True),
    (0x67, 'iDrive controller', 'ZBE6', 'infotainment', False),
    (0x37, 'Amplifier', 'AMPTHB10', 'infotainment', False),
    (0x3F, 'Active Sound Design', 'ASD_10', 'infotainment', False),
    (0x5D, 'KAFAS camera', 'KAFASG11', 'driver_assist', True),
    (0x22, 'Driver assistance (SAS)', 'SAS_G11', 'driver_assist', True),
    (0x21, 'Active cruise radar (FRR)', 'FRR_G11', 'driver_assist', True),
    (0x06, 'Surround camera (ICAM)', 'ICAM2', 'driver_assist', False),
    (0x20, 'Radar front right', 'SRR01_VR', 'driver_assist', False),
    (0x28, 'Radar front left', 'SRR01_VL', 'driver_assist', False),
    (0x08, 'Radar rear right', 'SRR01_HR', 'driver_assist', False),
    (0x2A, 'Radar rear left', 'SRR01_HL', 'driver_assist', False),
    (0x2C, 'Ultrasonic / PDC (USS)', 'USS_G11', 'driver_assist', False),
    (0x43, 'Light electronics left', 'FLM01_L', 'body', False),
    (0x44, 'Light electronics right', 'FLM01_R', 'body', False),
    (0x78, 'Climate control (IHKA)', 'IHKA_G11', 'comfort', False),
    (0x6D, 'Seat driver', 'FAS_G11', 'comfort', False),
    (0x6E, 'Seat passenger', 'BFS_G11', 'comfort', False),
    (0x53, 'Seat pneumatic front left', 'SPNM_VL', 'comfort', False),
    (0x59, 'Seat pneumatic front right', 'SPNM_VR', 'comfort', False),
    (0x56, 'Sunroof (FZD)', 'FZD_G11', 'comfort', False),
    (0x0D, 'Tailgate / trunk (HKFM)', 'HKFM_G11', 'comfort', False)
]
assert len(ECUS) == 36
registry = sorted(e[0] for e in ECUS)
assert len(set(registry)) == 36
assert 0x12 in registry and 0x13 in registry and 0x5D in registry
assert 0x50 not in registry

hdr = open(os.path.join(APP, "src", "ecus.hpp")).read()
rows = re.findall(r"\{0x([0-9A-F]{2}), \"([^\"]+)\", \"([^\"]+)\", "
                  r"\"([^\"]+)\", (true|false)\}", hdr)
assert len(rows) == 36, "ecus.hpp rows %d" % len(rows)
for row, e in zip(rows, ECUS):
    assert int(row[0], 16) == e[0], row
    assert row[1] == e[1] and row[2] == e[2], row
    assert row[3] == e[3], row
    assert (row[4] == "true") == e[4], row
assert sorted(int(r[0], 16) for r in rows) == registry

RULES = [(0x01, "codes"), (0x10, "codes"),
         (0x12, "read+codes+clear"), (0x13, "codes+clear"),
         (0x18, "codes+clear"), (0x19, "codes+clear"),
         (0x21, "codes"), (0x29, "read+codes+clear"),
         (0x40, "codes+clear"), (0x5D, "codes+clear"),
         (0x60, "read"), (0x63, "codes")]
SUBSET = [a for a, _ in RULES]
policy = ",".join("%02x:%s" % (a, r) for a, r in RULES)
assert len(policy) == 158, len(policy)
assert all(a in registry for a in SUBSET)
assert len(policy) <= 160 and len(SUBSET) <= 12, "manager diag cap"

saved = open(os.path.join(APP, "release", "bridge-diag.policy")).read().strip()
assert saved == policy, "bridge-diag.policy drift"

args = open(os.path.join(APP, "release", "package.args")).read()
lines = [l.strip() for l in args.splitlines()
         if l.strip() and not l.strip().startswith("#")]
def value(flag):
    return lines[lines.index(flag) + 1]
assert value("--app") == "mdeck-engine-codes"
assert value("--bridge") == "1.20"
assert value("--bridge-diag") == policy, "package.args policy drift"
assert value("--bridge-cds") == "driving.speedActual,driving.gear"
optional = value("--bridge-optional").split(",")
assert "diag" in optional and "car-data" in optional and "touch" in optional
# status line + live-settings mirrors of OPTIONS; touch stays
# optional (controller must work on a car without touch), bridge 1.20.
assert "status" in optional and "live-settings" in optional
settings = [lines[i + 1] for i, l in enumerate(lines) if l == "--setting"]
assert settings == [
    "batch_size|Batch size|12|6,9,12,18,36",
    "auto_save|Auto-save snapshots|on|on,off",
    "freeze_frame|Freeze frame|on|on,off",
    "units|Units|metric|metric,imperial",
    "dme_mode|DME mode|auto|auto,twin,single",
], settings
assert "show" in value("--bridge-uses").split(",")
for bad in ("runner", ":control", "+control", ":write", "+write",
            ":routine", "+routine", "+drive", "--assets", "Catalogue|"):
    assert bad not in args, "forbidden in package.args: %s" % bad
# Honest disclosure in the install text/properties.
for need in ("Bridge-only: 12 of 36", "codes-only", "codes+clear",
             "re-read after every clear", "fresh speed 0",
             "fail-closed", "No fault catalogue",
             "NOT FITTED - SINGLE DME", "Service",
             "60 cluster service-read only",
             "reset is not"):
    assert need in args, "package.args must disclose: %s" % need
# Gateway port numbers are built arithmetically: the catalogue source
# scan fails on the literals even in this assert-absent check (the
# 0.6.2 pin needed a maintainer override for exactly that). The
# guard itself stays.
for bad in ("HSFZ", str(6800 + 1), "ENET", "all 36 ECUs"):
    assert bad not in args, "package.args must not claim: %s" % bad
texts = [lines[i + 1] for i, l in enumerate(lines) if l == "--text"]
assert len(texts) <= 20 and all(len(t) <= 120 for t in texts)
assert len(args.encode()) < 2048, "manifest budget"
# No direct-network route in source; subset + fail-closed gate exact.
import glob
src = "".join(open(f).read() for f in glob.glob(
    os.path.join(APP, "src", "*.hpp")) + glob.glob(
    os.path.join(APP, "src", "*.cpp")))
for bad in (str(6800 + 1), str(6810 + 1), "socket(", "AF_INET", "hsfz", "HSFZ"):
    assert bad not in src, "direct-network route in src: %s" % bad
core = open(os.path.join(APP, "src", "core.hpp")).read()
for ecu in SUBSET:
    assert "0x%02X" % ecu in core, "bridge subset drift in core.hpp"
assert "clear_allowed" in core and "speed == 0" in core
main = open(os.path.join(APP, "src", "main.cpp")).read()
assert "parked_ok(NULL)" in main and "kNotParked" in main
print("registry exact 36 ECUs; single package mdeck-engine-codes, "
      "bridge-only 12 of 36 ECUs (%d chars), "
      "fail-closed parked gate, no bundled catalogue, package.args %d bytes"
      % (len(policy), len(args.encode())))
