from dataclasses import dataclass
from functools import lru_cache
import json
import math
from pathlib import Path

MODEL_PATH = Path(__file__).with_suffix('.json')
MAX_SET_SIZE = 6


@lru_cache(maxsize=1)
def calibration():
    return json.loads(MODEL_PATH.read_text())


def single_set_mbps(engines, input_bytes):
    block = _effective_block(input_bytes)
    return 300.0 * block / single_set_interval_cycles(engines, block)


def _effective_block(input_bytes):
    if not math.isfinite(input_bytes) or input_bytes <= 0:
        raise ValueError('input bytes must be finite and positive')
    fit = calibration()['time_model']
    return min(max(float(input_bytes), fit['minimum_block_bytes']), fit['maximum_block_bytes'])


def single_set_interval_cycles(engines, block_bytes):
    if isinstance(engines, bool) or not isinstance(engines, int) or not 1 <= engines <= MAX_SET_SIZE:
        raise ValueError('throughput calibration supports 1..6 engines per set')
    block = _effective_block(block_bytes)
    q = calibration()['time_model']['parameters']
    lz = q['a'] * block / engines
    entropy = q['h'] + q['g'] * block
    return max(lz, entropy)


@dataclass(frozen=True)
class ThroughputEstimate:
    model_version: str
    input_bytes: int
    effective_block_bytes: int
    target_frequency_mhz: float
    model_parameters: dict
    per_set_interval_cycles: tuple
    per_set_mbps_300: tuple
    mbps_300: float
    mbps: float
    warnings: tuple

    @property
    def lookup_bytes(self):
        return self.effective_block_bytes


def estimate(layout, config, target_frequency_mhz=300.0, input_bytes=None, mode='plain'):
    if mode not in ('plain', 'dictionary'):
        raise ValueError('mode must be plain or dictionary')
    if not layout:
        raise ValueError('layout must contain at least one set')
    if not math.isfinite(target_frequency_mhz) or target_frequency_mhz <= 0:
        raise ValueError('target frequency must be finite and positive')
    maximum = 1 << config['MAX_FILE_LOG']
    requested = maximum if input_bytes is None else input_bytes
    if not isinstance(requested, int) or not 0 < requested <= maximum:
        raise ValueError('representative input bytes must be in [1, MAX_FILE capacity]')
    data = calibration()
    reference = data['reference_config']
    warnings = []
    if mode == 'dictionary':
        warnings.append('Dictionary uses the same plain-calibrated time model; no dictionary-specific time fit')
    block = min(requested, 1 << config['BLOCK_LOG'])
    if config['BLOCK_LOG'] != reference['BLOCK_LOG']:
        warnings.append('Block-size proxy: B=min(input, configured block, 128KiB); other block-size kernels were not fitted')
    effective = int(_effective_block(block))
    if effective != block:
        warnings.append('Effective block clamped to fitted 1KiB..128KiB range; outside-range block behavior is unvalidated')
    if requested > data['time_model']['maximum_validated_file_bytes']:
        warnings.append('Files above 1MiB are unvalidated; model assumes steady-state multi-block throughput')
    changed = [key for key in ('WINDOW_LOG', 'SRC_SHORT_HASH_LOG', 'SRC_LONG_HASH_LOG',
                               'LIT_HEADER_BURST_BEATS', 'LIT_ENC_BURST_BEATS',
                               'RAW_LITERAL_BURST_BEATS', 'SEQ_HEADER_BURST_BEATS',
                               'SEQ_PAYLOAD_BURST_BEATS') if config[key] != reference[key]]
    if changed:
        warnings.append('Reference time-model proxy; effects not calibrated for: ' + ', '.join(changed))
    if len(layout) > 1:
        warnings.append('Independent-set sum assumes balanced work and no extra shared-writer contention')
    warnings.append('Fitted Silesia effective intervals; coefficients do not identify individual RTL stage latency or stall causes')
    warnings.append('Silesia estimate at assumed clock; achieved frequency is not predicted')
    intervals = tuple(single_set_interval_cycles(n, effective) for n in layout)
    per_set = tuple(300.0 * effective / interval for interval in intervals)
    total = sum(per_set)
    return ThroughputEstimate(data['version'], requested, effective, target_frequency_mhz,
                              dict(data['time_model']['parameters']), intervals,
                              per_set, total, total*target_frequency_mhz/300.0, tuple(warnings))


def efficient_set_size(input_bytes, fraction=0.95):
    base = single_set_mbps(1, input_bytes)
    return max(n for n in range(1, MAX_SET_SIZE+1)
               if single_set_mbps(n, input_bytes) >= fraction*n*base)
