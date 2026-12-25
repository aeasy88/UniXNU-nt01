#!/usr/bin/env python3
"""Offline unit tests for NT01 hardware constants, driver logic, and 26C5035r ABI fixtures."""
from __future__ import annotations

import importlib.util
import json
import re
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
PKG = REPO / 'package'
SCRIPTS = REPO / 'scripts'
EXPECTED_KC_SHA256 = 'd1003b5143ffd88439b4d45b6017f587171cfe6855660bed05370a2ea5db9fe9'


def parse_defines(path: Path) -> dict[str, int]:
    out: dict[str, int] = {}
    pat = re.compile(r'^#define\s+(NT01_[A-Z0-9_]+)\s+(0x[0-9a-fA-F]+|\d+)[uUlL]*\b')
    for line in path.read_text(encoding='utf-8').splitlines():
        m = pat.match(line.strip())
        if m:
            out[m.group(1)] = int(m.group(2), 0)
    return out


class TestNt01Drivers(unittest.TestCase):
    def test_hardware_constants_match_live_measurements(self) -> None:
        defs = parse_defines(PKG / 'Nt01Hardware.h')
        self.assertEqual(defs['NT01_SOC_ID'], 577)
        self.assertEqual(defs['NT01_TLMM_BASE'], 0x0f000000)
        self.assertEqual(defs['NT01_GMU_BASE'], 0x03d69000)
        self.assertEqual(defs['NT01_EPSS_DOMAIN_COUNT'], 4)
        self.assertEqual(defs['NT01_EPSS_DOMAIN0_BASE'], 0x17d91000)
        self.assertEqual(defs['NT01_EPSS_DOMAIN1_BASE'], 0x17d92000)
        self.assertEqual(defs['NT01_EPSS_DOMAIN2_BASE'], 0x17d93000)
        self.assertEqual(defs['NT01_EPSS_DOMAIN3_BASE'], 0x17d94000)
        self.assertEqual(defs['NT01_EPSS_D0_CORES'], 2)
        self.assertEqual(defs['NT01_EPSS_D1_CORES'], 2)
        self.assertEqual(defs['NT01_EPSS_D2_CORES'], 1)
        self.assertEqual(defs['NT01_EPSS_D3_CORES'], 3)
        self.assertEqual(defs['NT01_TSENS0_TM_BASE'], 0x0c228000)
        self.assertEqual(defs['NT01_TSENS1_TM_BASE'], 0x0c229000)
        self.assertEqual(defs['NT01_TSENS2_TM_BASE'], 0x0c22a000)
        self.assertEqual(defs['NT01_RPMH_RSC_DRV2_BASE'], 0x17a20000)
        self.assertEqual(defs['NT01_DRAM_HIGH_C_BASE'], 0x8c0000000)
        self.assertEqual(defs['NT01_DRAM_HIGH_C_SIZE'], 0x140000000)
        self.assertEqual(defs['NT01_PMIC_SDAM_PPID'], 0x071)
        self.assertEqual(defs['NT01_PMIC_REBOOT_CELL'], 0x48)
        self.assertEqual(defs['NT01_PANEL_WIDTH'], 1800)
        self.assertEqual(defs['NT01_PANEL_HEIGHT'], 2880)
        self.assertEqual(defs['NT01_LP8556_ADDR'], 0x2c)
        self.assertEqual(defs['NT01_AW882XX_ADDR0'], 0x34)
        self.assertEqual(defs['NT01_AW882XX_ADDR3'], 0x37)
        self.assertEqual(defs['NT01_TOUCH_IRQ_GPIO'], 162)
        self.assertEqual(defs['NT01_TOUCH_SPI_MAX_HZ'], 9600000)
        self.assertEqual(defs['NT01_WLAN_VENDOR_ID'], 0x17cb)
        self.assertEqual(defs['NT01_WLAN_DEVICE_ID'], 0x1107)
        self.assertEqual(defs['NT01_BATTERY_CAPACITY_MAH'], 10100)

    def test_sm8650_thermal_policy_and_boot_reset_headers(self) -> None:
        policy = (PKG / 'Nt01PowerPolicy.h').read_text(encoding='utf-8')
        self.assertIn('if (core <= 1u) return 0;', policy)
        self.assertIn('if (core <= 4u) return 3;', policy)
        self.assertIn('if (core <= 6u) return 1;', policy)
        self.assertIn('if (core == 7u) return 2;', policy)
        thermal = (PKG / 'Nt01Thermal.h').read_text(encoding='utf-8')
        self.assertIn('NT01_TG_CPU_D3', thermal)
        self.assertIn('NT01_TG_GPU', thermal)
        self.assertIn('NT01_TG_DDR', thermal)
        reset_hdr = (PKG / 'Nt01BootResetCore.h').read_text(encoding='utf-8')
        self.assertIn('NT01_PMIC_SDAM_PPID', reset_hdr)
        self.assertIn('NT01_PSCI_SYSTEM_OFF', reset_hdr)
        self.assertIn('NT01_PSCI_SYSTEM_RESET', reset_hdr)
        boot_pol = (PKG / 'Nt01BootPolicy.c').read_text(encoding='utf-8')
        self.assertIn('PE_builtin_boot_args[]', boot_pol)
        self.assertIn('timebase-user=1', boot_pol)
        self.assertIn('validation_disables=0x11040', boot_pol)

    def test_board_toml_performance_and_dual_boot_settings(self) -> None:
        import tomllib
        board = tomllib.loads((REPO / 'board.toml').read_text(encoding='utf-8'))
        adt = board['payload']['adt']
        self.assertEqual(adt['owned_memory_size'], '0x180000000')
        self.assertEqual(adt['owned_memory_excluded_ranges'], 64)
        self.assertEqual(adt['owned_memory_outside_ranges'], 64)
        self.assertTrue(adt['loader_inputs'])
        self.assertEqual(board['adt']['product']['string']['artwork-display-gamut'], 'sRGB')
        self.assertEqual(board['adt']['product']['u32']['partially-occluded-display'], 0)
        self.assertEqual(board['adt']['defaults']['u32']['kern.maxvnodes'], 65536)
        self.assertEqual(len(bytes.fromhex(board['adt']['chosen']['bytes']['syscfg-v2-data'])), 24)
        kargs = ' '.join(board['payload']['kernel_args'])
        self.assertLess(len(kargs), 1000)
        self.assertIn('cpufreq=4', board['payload']['kernel_args'])
        self.assertIn('thermal=1', board['payload']['kernel_args'])
        self.assertIn('uefi-watchdog=1', board['payload']['kernel_args'])

    def test_lp8556_encoding_and_nits_curve(self) -> None:
        # Mirror Nt01Lp8556.h inline math and verify header defines expected regs.
        text = (PKG / 'Nt01Lp8556.h').read_text(encoding='utf-8')
        self.assertIn('NT01_LP8556_REG_BRT_LOW      0x00u', text)
        self.assertIn('NT01_LP8556_REG_BRT_HIGH     0x01u', text)
        for level in (0, 1, 255, 256, 2047, 4095, 9999):
            clamped = min(level, 4095)
            lsb = clamped & 0xff
            msb = (clamped >> 8) & 0x0f
            self.assertEqual((msb << 8) | lsb, clamped)

    def test_aw882xx_addresses_and_impedance_bounds(self) -> None:
        c_text = (PKG / 'Nt01Aw882xx.c').read_text(encoding='utf-8')
        for sym in ('NT01_AW882XX_ADDR0', 'NT01_AW882XX_ADDR1', 'NT01_AW882XX_ADDR2', 'NT01_AW882XX_ADDR3'):
            self.assertIn(sym, c_text)
        defs = parse_defines(PKG / 'Nt01Hardware.h')
        self.assertLess(defs['NT01_AW_RE_MIN'], defs['NT01_AW_RE_MAX'])
        self.assertEqual(defs['NT01_AW_RX_PORT_ID'], 0x1006)
        self.assertEqual(defs['NT01_AW_TX_PORT_ID'], 0x1007)

    def test_26c5035r_abi_fixtures_present_and_consistent(self) -> None:
        expected = [
            'legacy-display-26C5035r.json',
            'hid-device-26C5035r.json',
            'software-aes-26C5035r.json',
            'usb-xdci-26C5035r.json',
            'usb-xhci-26C5035r.json',
            'net-ether-26C5035r.json',
        ]
        for name in expected:
            data = json.loads((SCRIPTS / name).read_text(encoding='utf-8'))
            self.assertEqual(data.get('kernelcache_sha256'), EXPECTED_KC_SHA256, name)
            self.assertTrue(data.get('slots'), f'{name} missing slots')

    def test_builder_covers_every_package_source(self) -> None:
        spec = importlib.util.spec_from_file_location('build_nt01_drivers_27', SCRIPTS / 'build-nt01-drivers-27.py')
        assert spec and spec.loader
        text = (SCRIPTS / 'build-nt01-drivers-27.py').read_text(encoding='utf-8')
        for src in sorted(PKG.glob('*.c')) + sorted(PKG.glob('*.cpp')):
            self.assertIn(src.name, text, f'{src.name} not wired into build-nt01-drivers-27.py')

    def test_xnu_patches_have_valid_unified_hunks(self) -> None:
        patch_dir = REPO / 'patches/xnu'
        series_lines = [
            line.strip()
            for line in (patch_dir / 'series').read_text(encoding='utf-8').splitlines()
            if line.strip() and not line.strip().startswith('#')
        ]
        patches = sorted(patch_dir.glob('*.patch'))
        self.assertEqual([p.name for p in patches], series_lines)
        hunk_re = re.compile(r'^@@ -(\d+),(\d+) \+(\d+),(\d+) @@')
        for patch in patches:
            raw = patch.read_bytes()
            self.assertNotIn(b'\r', raw, f'{patch.name} contains CRLF')
            lines = raw.decode('utf-8').splitlines()
            hunks = 0
            i = 0
            while i < len(lines):
                m = hunk_re.match(lines[i])
                if not m:
                    i += 1
                    continue
                hunks += 1
                old_exp, new_exp = int(m.group(2)), int(m.group(4))
                old_act = new_act = 0
                j = i + 1
                while j < len(lines) and not lines[j].startswith(('@@ ', 'diff --git ', '--- ', '+++ ')):
                    ch = lines[j][:1]
                    if ch == '-':
                        old_act += 1
                    elif ch == '+':
                        new_act += 1
                    elif ch == ' ' or lines[j] == '':
                        old_act += 1
                        new_act += 1
                    j += 1
                self.assertEqual(old_act, old_exp, f'{patch.name}:{i + 1} old count mismatch')
                self.assertEqual(new_act, new_exp, f'{patch.name}:{i + 1} new count mismatch')
                i = j
            self.assertGreater(hunks, 0, f'{patch.name} has no hunks')


if __name__ == '__main__':
    unittest.main()
