import os
import unittest

from base.supervisor import SIO2Jail
from base.paths import *


class TestFakeTime(unittest.TestCase):
    CLOCK_GETTIME_PATH = os.path.join(TEST_BIN_PATH, 'time-clock-gettime')
    RDTSC_PATH = os.path.join(TEST_BIN_PATH, 'time-rdtsc')
    RDTSCP_PATH = os.path.join(TEST_BIN_PATH, 'time-rdtscp')
    RDTSC_TWICE_PATH = os.path.join(TEST_BIN_PATH, 'time-rdtsc-twice')
    NOTIME_PATH = os.path.join(TEST_BIN_PATH, 'time-notime')
    CLOCK_COARSE_PATH = os.path.join(TEST_BIN_PATH, 'time-clock-coarse')
    TIME_PATH = os.path.join(TEST_BIN_PATH, 'time-time')
    SYSINFO_PATHS = [os.path.join(TEST_BIN_PATH, 'time-sysinfo'),
                     os.path.join(TEST_BIN_PATH, 'time-sysinfo_32')]
    FAKE_MODES = ['random', 'zero']

    def setUp(self):
        self.sio2jail = SIO2Jail()

    def test_clock_gettime_allowed_by_default(self):
        result = self.sio2jail.run(self.CLOCK_GETTIME_PATH)
        self.assertEqual(result.supervisor_return_code, 0)
        self.assertTrue(any('OK' in line for line in result.stdout))

    def assertBlocked(self, path):
        for mode in self.FAKE_MODES:
            with self.subTest(mode=mode):
                result = self.sio2jail.run(
                    path, extra_options=['--fake-time', mode])
                self.assertEqual(result.supervisor_return_code, 0)
                self.assertIn('BLOCKED', result.stdout)

    def test_clock_gettime_fake(self):
        # vDSO is hidden, so libc falls back to the syscall
        self.assertBlocked(self.CLOCK_GETTIME_PATH)

    def test_clock_coarse_allowed_by_default(self):
        result = self.sio2jail.run(self.CLOCK_COARSE_PATH)
        self.assertEqual(result.supervisor_return_code, 0)
        self.assertTrue(any('OK' in line for line in result.stdout))

    def test_clock_coarse_fake(self):
        self.assertBlocked(self.CLOCK_COARSE_PATH)

    def test_time_allowed_by_default(self):
        result = self.sio2jail.run(self.TIME_PATH)
        self.assertEqual(result.supervisor_return_code, 0)
        self.assertTrue(any('OK' in line for line in result.stdout))

    def test_time_fake(self):
        self.assertBlocked(self.TIME_PATH)

    def test_sysinfo_fake(self):
        for path in self.SYSINFO_PATHS:
            for mode in self.FAKE_MODES:
                with self.subTest(path=path, mode=mode):
                    result = self.sio2jail.run(
                        path, extra_options=['--fake-time', mode])
                    self.assertEqual(result.supervisor_return_code, 0)
                    self.assertIn('UPTIME 0', result.stdout)
                    self.assertIn('RAM OK', result.stdout)

    def test_rdtsc_emulated_random(self):
        result = self.sio2jail.run(
            self.RDTSC_PATH,
            extra_options=['--fake-time', 'random'])
        self.assertEqual(result.supervisor_return_code, 0)
        self.assertTrue(any('TSC' in line for line in result.stdout))

    def test_rdtsc_emulated_zero(self):
        result = self.sio2jail.run(
            self.RDTSC_PATH,
            extra_options=['--fake-time', 'zero'])
        self.assertEqual(result.supervisor_return_code, 0)
        self.assertTrue(any('TSC' in line for line in result.stdout))

    def test_rdtscp_emulated_random(self):
        result = self.sio2jail.run(
            self.RDTSCP_PATH,
            extra_options=['--fake-time', 'random'])
        self.assertEqual(result.supervisor_return_code, 0)
        self.assertTrue(any('TSC' in line for line in result.stdout))

    def test_rdtscp_emulated_zero(self):
        result = self.sio2jail.run(
            self.RDTSCP_PATH,
            extra_options=['--fake-time', 'zero'])
        self.assertEqual(result.supervisor_return_code, 0)
        self.assertTrue(any('TSC' in line for line in result.stdout))

    def test_rdtsc_returns_random_values(self):
        result = self.sio2jail.run(
            self.RDTSC_TWICE_PATH,
            extra_options=['--fake-time', 'random'])
        # Real RDTSC is monotonically increasing with tiny diffs (~20-100 cycles).
        # Random emulation produces unrelated values: b < a or huge diff.
        self.assertEqual(result.supervisor_return_code, 0)
        self.assertTrue(any('RANDOM' in line for line in result.stdout),
                        "Emulated RDTSC should return random (non-monotonic) values")

    def test_rdtsc_returns_zero(self):
        result = self.sio2jail.run(
            self.RDTSC_TWICE_PATH,
            extra_options=['--fake-time', 'zero'])
        # Both RDTSC calls return 0, so values are the same
        self.assertEqual(result.supervisor_return_code, 0)
        self.assertTrue(any('MONOTONIC 0 0' in line for line in result.stdout),
                        "Zero mode RDTSC should return 0")

    def test_notime_program_unaffected_random(self):
        result = self.sio2jail.run(
            self.NOTIME_PATH,
            extra_options=['--fake-time', 'random'])
        self.assertEqual(result.supervisor_return_code, 0)
        self.assertTrue(any('OK' in line for line in result.stdout))

    def test_notime_program_unaffected_zero(self):
        result = self.sio2jail.run(
            self.NOTIME_PATH,
            extra_options=['--fake-time', 'zero'])
        self.assertEqual(result.supervisor_return_code, 0)
        self.assertTrue(any('OK' in line for line in result.stdout))
