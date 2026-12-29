"""Protocol/measurement checks. Synthetic frames here are never lab evidence."""
import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from ppg_viewer import State, sample_rates


class AccelerationTests(unittest.TestCase):
    def setUp(self):
        self.state = State()
        self.state.connected = True
        self.state.feed('# PPG_START session=1', 100)
        self.state.feed('D,1,0,10000,12000,18000', 100)

    def test_signed_axes_are_independent_of_ppg_and_csv(self):
        before = self.state.snapshot(100)
        self.assertIsNone(before['acceleration'])
        self.assertIsNone(self.state.feed('A,-32768,32767,0', 100))
        after = self.state.snapshot(100)
        axes = after['acceleration']
        self.assertEqual(tuple(axes[key] for key in ('ax', 'ay', 'az')), (-32768, 32767, 0))
        for key in ('points', 'received', 'seq_gaps', 'bpm', 'metrics', 'invalid_frames'):
            self.assertEqual(after[key], before[key], key)
        # The next optical sample still follows the original CSV schema.
        point = self.state.feed('D,1,1,20000,12001,18001', 100.01)
        self.assertEqual(point[:5], (1, 1, 20000, 12001, 18001))

    def test_legacy_imu_console_output(self):
        state = State()
        state.connected = True
        state.feed('# PPG_START session=15', 100)
        line = '# IMU ax=56 ay=-4 az=18944'
        self.assertIsNone(state.feed(line, 100))
        axes = state.snapshot(100)['acceleration']
        self.assertEqual(tuple(axes[key] for key in ('ax', 'ay', 'az')), (56, -4, 18944))

    def test_malformed_axes_do_not_change_ppg(self):
        before = self.state.snapshot(100)
        for line in ('A,1,2', 'A,1,2,3,4', 'A,0,1,abc', 'A,32768,0,0', 'A,0,-32769,0'):
            with self.subTest(line=line):
                self.assertIsNone(self.state.feed(line, 100))
                after = self.state.snapshot(100)
                self.assertIsNone(after['acceleration'])
                self.assertEqual(after['points'], before['points'])
                self.assertEqual(after['bpm'], before['bpm'])

    def test_old_axes_do_not_survive_stale_input_or_capture_boundaries(self):
        self.state.feed('A,1,2,3', 100)
        self.state.feed('D,1,1,3000000,12001,18001', 103)
        self.assertIsNone(self.state.snapshot(103)['acceleration'])
        self.state.feed('D,1,2,4000000,12002,18002', 104)
        for signal in ('# PPG_STOP', '# PPG_START session=2', '# ERROR fifo_read_failed'):
            with self.subTest(signal=signal):
                self.state.feed('# PPG_START', 104)
                self.state.feed('A,3,2,1', 104)
                self.assertIsNotNone(self.state.snapshot(104)['acceleration'])
                self.state.feed(signal, 104)
                self.assertIsNone(self.state.snapshot(104)['acceleration'])

    def test_disconnect_hides_latest_axes(self):
        self.state.feed('A,1,2,3', 100)
        self.state.connected = False
        self.assertIsNone(self.state.snapshot(100)['acceleration'])

    def test_stop_suppresses_buffered_samples_until_new_capture(self):
        self.state.set_streaming(False, 100)
        self.state.feed('A,1,2,3', 100.01)
        self.assertIsNone(self.state.snapshot(100.01)['acceleration'])
        self.state.set_streaming(True, 101)
        self.assertIsNone(self.state.snapshot(101)['acceleration'])
        self.state.feed('A,0,0,16384', 101.01)
        self.assertEqual(self.state.snapshot(101.01)['acceleration']['az'], 16384)


class MeasurementTests(unittest.TestCase):
    def test_scheduling_counters_follow_their_own_session(self):
        state = State()
        state.feed('M,1,100,1000000,0,0,0,1,0', 1.0)
        self.assertIsNone(state.snapshot(1.0)['scheduling'])  # Legacy firmware.
        state.feed('Q,1,0,75,4000,499000', 1.0)
        self.assertEqual(state.snapshot(1.0)['scheduling']['log_queue_peak'], 75)
        state.feed('# PPG_START session=2', 2.0)
        state.feed('M,2,100,1000000,0,0,0,1,0', 3.0)
        state.feed('Q,1,1,128,4200,510000', 3.0)
        self.assertIsNone(state.snapshot(3.0)['scheduling'])

    def test_board_quality_expires_and_invalid_state_clears_bpm(self):
        s=State()
        s.connected=True
        s.feed("D,1,0,10000,80000,90000",1.0)
        s.feed("M,1,100,1000000,0,0,0,1,0",1.0)
        s.feed("S,1,1000000,VALID,72.0,0.91,0,0,100.0",1.0)
        self.assertEqual(s.snapshot(1.0)["board_quality"]["bpm"],72)
        s.feed("D,1,1,20000,80000,90000",4.1)
        s.feed("S,1,1000000,VALID,72.0,0.91,0,0,100.0",4.1)
        self.assertIsNone(s.snapshot(4.1)["board_quality"])
        s.feed("S,1,2000000,NO_CONTACT,0,0,1,0,100.0",4.2)
        self.assertIsNone(s.snapshot(4.2)["board_quality"]["bpm"])
        self.assertTrue(s.snapshot(4.2)["board_quality"]["alert"])
        s.feed("# PPG_STOP",4.3)
        self.assertIsNone(s.snapshot(4.3)["board_quality"])

    def make_run(self, hz=100, gap=False, overflow=0, log_drops=None):
        state = State()
        state.connected = True
        state.feed('D,1,0,10000,12000,18000', 100.0)
        state.feed('M,1,1,10000,0,0,0,1,0', 100.0)
        state.begin_measurement('bench', 100.0, seconds=30)
        for i in range(1, 30 * hz + 1):
            seq = i + (1 if gap and i > hz else 0)
            state.feed(f'D,1,{seq},{10000 + round(i*1e6/hz)},12000,18000', 100+i/hz)
        state.feed(f'M,1,{30*hz+1},30010000,0,{overflow},{overflow},1,0', 130.0)
        if log_drops is not None:
            state.feed(f'Q,1,{log_drops},128,4200,499000', 130.0)
        state.finish_due(130.0)
        return state

    def test_log_queue_drop_fails_delivery_even_with_contiguous_optical_data(self):
        state = self.make_run(log_drops=1)
        self.assertFalse(state.result['checks']['no_log_queue_drop'])
        self.assertFalse(state.result['rate_and_delivery_pass'])

    def test_live_100_hz_and_metrics_frame(self):
        state = self.make_run()
        self.assertEqual(state.invalid_frames, 0)
        self.assertTrue(state.result['rate_and_delivery_pass'])
        self.assertAlmostEqual(state.result['device_delivery_hz_per_channel'], 100)
        self.assertFalse(state.result['wrist_contact_reported'])

    def test_nominal_setting_does_not_pass_slow_delivery(self):
        state = self.make_run(hz=25)
        self.assertFalse(state.result['rate_and_delivery_pass'])
        self.assertAlmostEqual(state.result['host_delivery_hz_per_channel'], 25)

    def test_gap_and_fifo_loss_fail_acceptance(self):
        self.assertFalse(self.make_run(gap=True).result['rate_and_delivery_pass'])
        self.assertFalse(self.make_run(overflow=1).result['rate_and_delivery_pass'])

    def test_stale_metrics_and_restarts_fail(self):
        state = State()
        state.connected = True
        state.feed('D,1,0,10000,12,18', 100)
        state.begin_measurement('bench', 100, seconds=30)
        state.feed('D,2,0,10000,12,18', 129)
        state.finish_due(130)
        self.assertFalse(state.result['rate_and_delivery_pass'])
        self.assertFalse(state.result['checks']['no_restart'])

    def test_bad_samples_not_logged(self):
        state = State()
        for line in ['D,1,0,10000,999999,1', 'D,1,0', 'M,1,nan']:
            self.assertIsNone(state.feed(line, 100))
        self.assertEqual(state.invalid_frames, 3)
        self.assertEqual(state.received, 0)

    def test_single_sample_cannot_claim_rate(self):
        self.assertEqual(sample_rates([(1, 0, 10000, 12, 18, 100)]), (None, None))


if __name__ == '__main__':
    unittest.main()
