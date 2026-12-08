import json
import math
from pathlib import Path

MODEL_VERSION = 'packed2b-final-postroute'
COEFFICIENT_PATH = Path(__file__).with_name('resource_model_packed.json')


def interpolate(x, points):
    points = sorted(points)
    for left, right in zip(points, points[1:]):
        if x <= right[0]:
            break
    else:
        left, right = points[-2:]
    return left[1] + (right[1] - left[1]) * (x - left[0]) / (right[0] - left[0])


def hash_uram(log):
    return 0 if log == 0 else 2 * 2 ** max(0, log - 13)


def uram(config, engines):
    w, b = config['WINDOW_LOG'], config['BLOCK_LOG']
    return engines * (hash_uram(config['SRC_SHORT_HASH_LOG'])
                      + hash_uram(config['SRC_LONG_HASH_LOG'])
                      + 2 * 2 ** max(0, w - 16)
                      + 2 ** max(0, b - 14)
                      + 2 * math.ceil(3 * (w + 1) / 72) * 2 ** max(0, b - 14))


def bram(config, layout):
    n, s = sum(layout), len(layout)
    b, w = config['BLOCK_LOG'], config['WINDOW_LOG']
    axi = 72.5 if s == 1 else 72.5 + 15.5 * s
    index = 0 if s == 1 else (8 + 16 * int(len(set(layout)) == 1)
                              + 2 * sum(x > 1 for x in layout))
    canon = s * (1 if max(layout) == 1 else 2)
    stage = max(1, 2 ** (b - 12)) + (0.5 if b >= 17 else 0)
    entropy_delta = (0.5 * int(b >= 14) + 1.5 * int(b >= 17)
                     + 0.5 * int(w >= 19 and b >= 14))
    value = axi + 3.5 * n + 20.5 * s + canon + index
    value += n * (stage - 1) + s * entropy_delta
    value += s * int(config['LIT_HEADER_BURST_BEATS'] >= 128)
    value += 4 * s * int(config['LIT_ENC_BURST_BEATS'] >= 128)
    value += n * int(config['RAW_LITERAL_BURST_BEATS'] >= 128)
    value += 2 * s * int(config['SEQ_PAYLOAD_BURST_BEATS'] >= 64)
    return value


def predict(mode, layout, config, coefficients=None):
    if mode != 'plain':
        raise ValueError('This 2-byte/2-bank hardware supports plain mode only; '
                         'dictionary resources cannot be inferred from this sweep')
    if not layout or any(not isinstance(n, int) or n < 1 for n in layout):
        raise ValueError('LZ_SETS must contain positive integers')
    if len(set(layout)) != 1:
        raise ValueError('LZ_SETS must use the same engine count in every set')
    data = coefficients or json.loads(COEFFICIENT_PATH.read_text())
    n, s = sum(layout), len(layout)
    warnings = []
    if n > 4 or s > 4 or max(layout) > 2:
        warnings.append('Topology fit covers N=1..4, S=1,2,4, max set size=2; '
                        '(6,1) and (3,2) are held-out checks; larger layouts extrapolate')
    if max(layout) > 3:
        warnings.append('Set sizes 4,5,6 have no fitted topology samples; size 6 '
                        'was checked once in validation, not used for fitting')
    for key, (low, high) in data['log_ranges'].items():
        v = config[key]
        if v != 0 and not low <= v <= high:
            warnings.append(f'{key}={v} is outside measured [{low}, {high}]')
    if config['WINDOW_LOG'] < 1 or config['BLOCK_LOG'] < 1:
        raise ValueError('WINDOW_LOG and BLOCK_LOG must be positive')
    if not 9 <= config['MAX_FILE_LOG'] <= 39:
        raise ValueError('MAX_FILE_LOG must leave 1..31 epoch bits (9..39)')
    result = {}
    for resource in ('LUT', 'FF'):
        coef = data[resource]
        value = sum(a * x for a, x in zip(coef['topology'], (1, n, s, int(s > 1))))
        value += n * coef['max_file_slope'] * (config['MAX_FILE_LOG'] - 10)
        value += n * interpolate(config['WINDOW_LOG'], coef['window'])
        value += s * interpolate(config['BLOCK_LOG'], coef['block'])
        for key, base, label in (('SRC_SHORT_HASH_LOG', 12, 'short'),
                                 ('SRC_LONG_HASH_LOG', 13, 'long')):
            log = config[key]
            value += n * (coef[label + '_disabled'] if log == 0
                          else coef[label + '_slope'] * (log - base))
        for key, delta in coef['burst'].items():
            base, end = data['burst_ranges'][key]
            factor = math.log2(config[key] / base) / math.log2(end / base)
            scale = (n / 4 if key == 'RAW_LITERAL_BURST_BEATS' else
                     1 if key == 'LIT_ENC_BURST_BEATS' else s / 2)
            value += delta * factor * scale
        result[resource] = max(0, value)
    result['BRAM36'] = bram(config, layout)
    result['URAM288'] = float(uram(config, n))
    result['DSP'] = float(57 * s + n * (6 * int(config['SRC_SHORT_HASH_LOG'] > 0)
                                      + 20 * int(config['SRC_LONG_HASH_LOG'] > 0)))
    for key, bounds in data['burst_ranges'].items():
        if not min(bounds) <= config[key] <= max(bounds):
            warnings.append(f'{key}={config[key]} extrapolates burst calibration {bounds}')
    if any(config[k] != value for k, value in data['fixed_bursts'].items()) and s == 1:
        warnings.append('Single-set burst interactions are not fitted; one mixed '
                        'held-out case checks them. BRAM retains mapping uncertainty')
    warnings.append('Fixed architecture: LZ77_BYTES=2, HASH_BANKS=2, HUF_BYTES=2, '
                    'HUF_TABLE_LANES=4, radix, reverse depth=256, mode depth=16, '
                    'compact PrefixPatch, sequence-header packing, dual-writer '
                    'overlap, full M2, AXI max burst 8 on enc1/sequence-header')
    if config['BLOCK_LOG'] in (11, 15, 16, 18) or config['WINDOW_LOG'] not in (10, 17, 19, 20):
        warnings.append('Intermediate log sizes use interpolation; BRAM mapping '
                        'thresholds may differ by half tiles or more')
    warnings.append('Calibration is routed U55C with Vivado 2023.2.2; applying '
                    'other device capacities does not validate Versal mapping or timing')
    warnings.append('BRAM is RAMB36 + RAMB18/2; kernel_util JSON may truncate half tiles')
    warnings.append('Plain mode uses SRC_* hash capacities; CHAIN_LOG, HASH_TABLE_LOG '
                    'and DICT_CAPACITY_LOG do not add dictionary hardware')
    return MODEL_VERSION, result, warnings
