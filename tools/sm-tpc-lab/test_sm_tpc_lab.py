import unittest
from types import SimpleNamespace
from unittest.mock import patch

import sm_tpc_lab as lab
import scan_max as scan


class SmTpcLabTests(unittest.TestCase):
    def test_verified_mask_requires_the_selected_card_and_verified_row(self):
        log = """TX: ===== target 1/2: 10de:1e09 @ 0000:03:00.0 =====
POST-FLR-TU10X: GPC-TPO EN_SW=0x1 STAT_GPC=0x0 STATUS_TPC=[0x2,0x0,0x0,0x0,0x0,0x0,0x0]
POST-FLR-TU10X: GPC-TPO VERIFIED active_gpcs=6
TX: ===== target 2/2: 10de:1e09 @ 0000:04:00.0 =====
TPC-EDIT: SKIPPED
"""
        self.assertEqual(lab.verified_mask(log, "03:00.0", 0), 0x3D)
        self.assertIsNone(lab.verified_mask(log, "04:00.0", 0))
        self.assertIsNone(lab.verified_mask(log.replace("VERIFIED", "MISMATCH"), "03:00.0", 0))
        self.assertIsNone(lab.verified_mask(log.replace("0x2,", "0xffffffff,"), "03:00.0", 0))

    def test_scan_defaults_to_warm_reboots(self):
        args = scan.build_parser().parse_args(
            ["--bdf", "03:00.0", "--gpc", "4", "--opencl-benchmark", "OpenCL-Benchmark"]
        )
        self.assertEqual(args.reboot_mode, "warm")

    def test_remote_boot_probe_treats_ssh_timeout_as_offline(self):
        host = scan.RemoteHost(
            SimpleNamespace(host="192.168.1.224", user="xrip", ssh="ssh", ssh_key="key")
        )
        timeout = scan.subprocess.TimeoutExpired(["ssh"], 8)
        with patch.object(scan.subprocess, "run", side_effect=timeout):
            result = host.ssh("cat /proc/sys/kernel/random/boot_id", allow_failure=True)
        self.assertEqual(result.returncode, 124)

    def test_wol_packet_has_standard_magic_prefix_and_mac_repeat(self):
        packet = scan.make_magic_packet("c4:62:37:00:b1:d8")
        self.assertEqual(len(packet), 102)
        self.assertEqual(packet[:6], b"\xff" * 6)
        self.assertEqual(packet[6:], bytes.fromhex("c4623700b1d8") * 16)
        with self.assertRaises(ValueError):
            scan.make_magic_packet("not-a-mac")

    def test_census_timeout_returns_a_failed_record_for_the_collector(self):
        timeout = lab.subprocess.TimeoutExpired(["census"], 30, stderr=b"GPU did not respond")
        with patch.object(lab.subprocess, "run", side_effect=timeout):
            result = lab.run_census("0000:04:00.0")
        self.assertEqual(result.returncode, 124)
        self.assertEqual(result.stderr, "GPU did not respond")

    def test_bdf_normalization(self):
        self.assertEqual(lab.normalize_bdf("03:00.0"), "0000:03:00.0")
        self.assertEqual(lab.normalize_bdf("00000000:06:00.0"), "0000:06:00.0")
        with self.assertRaises(ValueError):
            lab.normalize_bdf("0000:03:20.0")

    def test_plan_lists_all_masks_largest_first(self):
        masks = lab.ordered_masks()
        self.assertEqual(len(masks), 64)
        self.assertEqual(masks[0], 0x3F)
        self.assertEqual(masks[-1], 0)
        self.assertEqual([mask.bit_count() for mask in masks], sorted(
            [mask.bit_count() for mask in masks], reverse=True
        ))

    def test_candidate_config_targets_one_card_and_only_selected_tpcs(self):
        config = lab.make_tx_ini(
            "i_know_what_i_am_doing = 5\nchain_target = \\\\EFI\\\\ubuntu\\\\shimx64.efi\ntpc_unlock = all-off\n",
            [{"bdf": "0000:04:00.0", "gpc": 0, "mask": 0x05}],
        )
        self.assertIn("select_bdf = 0000:04:00.0", config)
        self.assertIn("gpc_unlock = GPC0", config)
        self.assertIn("tpc_unlock = all-off,GPC0.TPC0,GPC0.TPC2", config)

    def test_warm_candidate_locks_tpcs_outside_the_candidate_mask(self):
        config = lab.make_tx_ini(
            "tpc_unlock = all-off\n",
            [{"bdf": "0000:04:00.0", "gpc": 0, "mask": 0x02, "lock_mask": 0x3D}],
        )
        self.assertIn("tpc_unlock = all-off,GPC0.TPC1", config)
        self.assertIn("tpc_lock = GPC0.TPC0,GPC0.TPC2,GPC0.TPC3,GPC0.TPC4,GPC0.TPC5", config)
        with self.assertRaises(ValueError):
            lab.make_tx_ini(
                "",
                [{"bdf": "0000:04:00.0", "gpc": 0, "mask": 0x01, "lock_mask": 0x01}],
            )

    def test_final_profile_merges_two_cards_without_selecting_bdf04(self):
        config = lab.make_tx_ini(
            "i_know_what_i_am_doing = 5\ntpc_unlock = all-off\n",
            [
                {"bdf": "0000:03:00.0", "gpc": 4, "mask": 0x3F},
                {"bdf": "0000:06:00.0", "gpc": 5, "mask": 0x3F},
            ],
        )
        self.assertIn("select_bdf = 0000:03:00.0,0000:06:00.0", config)
        self.assertIn("gpc_unlock = GPC4,GPC5", config)
        self.assertEqual(config.count("TPC0"), 2)
        self.assertNotIn("0000:04:00.0", config)
        self.assertIn("tpc_unlock = all-off,GPC4.TPC0", config)

    def test_profile_uses_the_largest_passing_mask_only(self):
        profiles = lab.best_passing_profiles(
            [
                {
                    "schema": lab.SCHEMA,
                    "records": [
                        {"bdf": "03:00.0", "gpc": 4, "mask": 0x0F, "pass": True},
                        {"bdf": "03:00.0", "gpc": 4, "mask": 0x3F, "pass": False},
                        {"bdf": "06:00.0", "gpc": 5, "mask": 0x3F, "pass": True},
                        {"bdf": "04:00.0", "gpc": 0, "mask": 0x00, "pass": True},
                    ],
                }
            ]
        )
        self.assertEqual(
            profiles,
            [
                {"bdf": "0000:03:00.0", "gpc": 4, "mask": 0x0F},
                {"bdf": "0000:04:00.0", "gpc": 0, "mask": 0x00},
                {"bdf": "0000:06:00.0", "gpc": 5, "mask": 0x3F},
            ],
        )

    def test_clinfo_maps_device_ids_to_bdfs(self):
        text = """\
  Device Name                                     NVIDIA CMP 50HX
  Device PCI bus info (KHR)                       PCI-E, 0000:06:00.0
  Max compute units                               72
  Device Name                                     NVIDIA CMP 50HX
  Device PCI bus info (KHR)                       PCI-E, 0000:04:00.0
  Max compute units                               60
"""
        self.assertEqual(
            lab.parse_clinfo_devices(text),
            {
                "0000:06:00.0": {"device_id": 0, "compute_units": 72},
                "0000:04:00.0": {"device_id": 1, "compute_units": 60},
            },
        )

    def test_opencl_benchmark_requires_compiled_fp32_result_for_selected_device(self):
        output = """\
| Device ID      | 2                                                          |
| Compute Units  | 60 at 1545 MHz (3840 cores, 11.866 TFLOPs/s)               |
| Info: OpenCL C code successfully compiled.                                  |
| FP32   Compute   (float , fma  )                     15.722 TFLOPs/s ( 1x ) |
"""
        result = lab.parse_opencl_benchmark(output, 2)
        self.assertTrue(result["pass"])
        self.assertEqual(result["compute_units"], 60)
        self.assertEqual(result["fp32_tflops"], 15.722)
        self.assertFalse(lab.parse_opencl_benchmark(output, 1)["pass"])

    def test_candidate_pass_requires_topology_coverage_opencl_and_no_xid(self):
        census = {
            "cards": [
                {
                    "bdf": "0000:04:00.0",
                    "reported_sm_count": 62,
                    "observed_sm_count": 62,
                    "sm_ids": list(range(62)),
                }
            ]
        }
        benchmark = {
            "pass": True,
            "compute_units": 62,
            "clinfo_compute_units": 62,
            "fp32_tflops": 12.5,
            "device_id": 1,
        }
        result = lab.classify_evidence(
            "0000:04:00.0", 62, census, benchmark,
            "kernel: no Xid entries\n"
        )
        self.assertTrue(result["pass"])
        self.assertFalse(
            lab.classify_evidence(
                "0000:04:00.0", 62, census, benchmark,
                "NVRM: Xid (PCI:0000:04:00): 38\n"
            )["pass"]
        )
        self.assertFalse(
            lab.classify_evidence(
                "0000:04:00.0", 64, census, benchmark, ""
            )["pass"]
        )


if __name__ == "__main__":
    unittest.main()
