"""Only the receiver regression uses field data. Sender fixtures are synthetic."""
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import plot_metrics as pm


class Metrics(unittest.TestCase):
    def test_dashboard(self):
        source = ROOT / "docs/management/field/node_a.csv"
        pm.dashboard.field(pm.read(source), self.d/"field.svg")
        self.assertIn("100 m", "".join(ET.parse(self.d/"field.svg").getroot().itertext()))

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.d = Path(tmp.name)

    def test_field_capture(self):
        source = ROOT / "docs/management/field/node_a.csv"
        pm.receiver(source, self.d)
        self.assertEqual(list(pm.read(self.d/"receiver.csv")[0].values()),
                         ["75", "75", "-97", "-75.69", "-62", "-58"])
        self.assertEqual(len(ET.parse(self.d/"signal.svg").findall(".//{*}circle")), 75)

    def test_duplicate_receiver_id(self):
        path = self.d/"rx.csv"
        path.write_text("msg_id,receiver_status,receiver_uptime_ms,rssi_dbm\n"
                        "a,received,1,-70\na,received,2,-80\n")
        with self.assertRaises(ValueError):
            pm.receiver(path, self.d)

    def test_ui_pooling_and_local_error(self):
        head = "status,retries,rtt_ms,rssi,error\n"
        (self.d/"PT-04_outdoor_25m_AtoB_r1_ui.csv").write_text(
            head+"delivered,0,10,-70,\nfailed,0,,,offline\n")
        (self.d/"PT-04_outdoor_25m_AtoB_r2_ui.csv").write_text(
            head+"delivered,2,90,-71,\nfailed,3,,,Timeout / No ACK\n")
        pm.sender(self.d, self.d)
        row, = pm.read(self.d/"conditions.csv")
        self.assertEqual([row[k] for k in ("sent", "first_try", "recovered_by_retry",
                         "failed", "ui_send_errors")], ["3", "1", "1", "1", "1"])
        self.assertEqual(float(row["median_rtt_ms"]), 50)
        self.assertEqual(float(row["p95_rtt_ms"]), 90)
        self.assertEqual(float(row["final_loss_pct"]), 33.33)
        ET.parse(next(self.d.glob("*.svg")))

    def test_fw_all_lost(self):
        (self.d/"PT-01_los_1m_BtoA_r1_fw.csv").write_text(
            "acked,retries,rtt_ms,rssi_dbm\n0,3,,0\n")
        pm.sender(self.d, self.d)
        row, = pm.read(self.d/"conditions.csv")
        self.assertEqual(float(row["final_loss_pct"]), 100)
        self.assertEqual(row["mean_rtt_ms"], "")

    def test_pending_is_not_loss(self):
        (self.d/"PT-01_los_1m_BtoA_r1_ui.csv").write_text(
            "status,retries,rtt_ms,rssi,error\npending,0,,,\n")
        with self.assertRaises(ValueError):
            pm.sender(self.d, self.d)


if __name__ == "__main__":
    unittest.main()
