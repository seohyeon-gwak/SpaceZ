from functools import lru_cache
import json
from pathlib import Path

from .resource_model_packed import MODEL_VERSION as PLAIN_VERSION, predict as plain_predict

MODEL_VERSION = 'dictionary-delta'
COEFFICIENT_PATH = Path(__file__).with_suffix('.json')
CALIBRATED_BURSTS = dict(LIT_HEADER_BURST_BEATS=32, LIT_ENC_BURST_BEATS=32,
                         RAW_LITERAL_BURST_BEATS=64, SEQ_HEADER_BURST_BEATS=8,
                         SEQ_PAYLOAD_BURST_BEATS=16)


@lru_cache(maxsize=1)
def coefficients():
    data = json.loads(COEFFICIENT_PATH.read_text())
    if data['plain_model_version'] != PLAIN_VERSION:
        raise ValueError('Dictionary delta requires its calibrated plain model version')
    return data


def validate_dictionary_capacity(config):
    required = (1 << config['DICT_CAPACITY_LOG']) + (1 << config['BLOCK_LOG'])
    if required > 1 << config['MAX_FILE_LOG']:
        minimum = (required - 1).bit_length()
        raise ValueError(f'Dictionary plus one block requires MAX_FILE_LOG >= {minimum}')


def predict(layout, config):
    _, base, warnings = plain_predict('plain', layout, config)
    for source, dictionary in (('SRC_SHORT_HASH_LOG', 'CHAIN_LOG'),
                                ('SRC_LONG_HASH_LOG', 'HASH_TABLE_LOG')):
        if ((config[source] == 0) != (config[dictionary] == 0)
                or config[source] > config[dictionary]):
            raise ValueError('Dictionary/source hash configuration mismatch')
    validate_dictionary_capacity(config)
    data = coefficients()
    n, s = sum(layout), len(layout)
    delta = {}
    for resource in ('LUT', 'FF'):
        c = data[resource]
        hash_cost = 0.0
        for label, key in (('short', 'CHAIN_LOG'), ('long', 'HASH_TABLE_LOG')):
            h, term = config[key], c['hash'][label]
            hash_cost += (term['disabled'] if h == 0 else
                          term['log_slope'] * (h - term['reference_log']))
        delta[resource] = c['fixed'] + n * (c['engine'] + hash_cost) + s * c['per_set']
    b = data['BRAM36']
    delta['BRAM36'] = (b['fixed'] + s * b['per_set']
                      + sum(x > 1 for x in layout) * b['multi_context_per_set'])
    delta['URAM288'] = n * (
        sum(2 ** max(0, config[k] - 12) for k in ('CHAIN_LOG', 'HASH_TABLE_LOG')
            if config[k] > 0) + 2 * 2 ** max(0, config['DICT_CAPACITY_LOG'] - 16))
    delta['DSP'] = data['DSP_delta']

    warnings = [w for w in warnings if not w.startswith('Plain mode uses SRC_*')]
    warnings.append('Dictionary resources = unchanged plain prediction + dictionary2x/narrowdict delta; '
                    'dictionary hash logs are CHAIN_LOG/HASH_TABLE_LOG, not SRC_*')
    if max(layout) > 2 or s > 4:
        warnings.append('Dictionary topology extrapolation: validated at most 2 engines/set and 4 sets; '
                        'large-capacity replicated layouts were not validated')
    for key in ('CHAIN_LOG', 'HASH_TABLE_LOG'):
        h = config[key]
        if h != 0 and not 14 <= h <= 16:
            warnings.append(f'Dictionary {key}={h} extrapolates hash slopes fitted at logs 14..16; '
                            'log 13 was checked only in the long-only configuration')
    if not 15 <= config['DICT_CAPACITY_LOG'] <= 20:
        warnings.append('Dictionary capacity extrapolation: DICT_CAPACITY_LOG samples cover 15..20')
    changed = [k for k, v in CALIBRATED_BURSTS.items() if config[k] != v]
    if changed:
        warnings.append('Dictionary burst interactions unvalidated; inherited plain coefficients for: '
                        + ', '.join(changed))
    warnings.append('Dictionary extra LUT/FF width effects remain residual error; '
                    'four validation configurations: max LUT error 2.30%, FF 2.00%, not guaranteed bounds')
    return MODEL_VERSION, {k: base[k] + delta[k] for k in base}, warnings
