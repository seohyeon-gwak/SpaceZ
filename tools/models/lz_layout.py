import re
import sys
from typing import Sequence, Tuple

MAX_SETS = 64
MAX_TOTAL_ENGINES = 256


def validate_engine_count(total: int) -> None:
    if total > MAX_TOTAL_ENGINES:
        raise ValueError(f"LZ_SETS supports at most {MAX_TOTAL_ENGINES} engines in total (n * k)")


def parse_lz_sets(text: str) -> Tuple[int, ...]:
    pair = re.fullmatch(r"\(\s*([1-9][0-9]*)\s*,\s*([1-9][0-9]*)\s*\)", text.strip())
    if not pair:
        raise ValueError("LZ_SETS must be (engines per set, number of sets), e.g. (2,4)")
    engines, sets = pair.groups()
    if len(engines) > 1 or int(engines) > 8:
        raise ValueError("each set supports at most 8 LZ77 engines")
    if len(sets) > len(str(MAX_SETS)) or int(sets) > MAX_SETS:
        raise ValueError(f"LZ_SETS supports at most {MAX_SETS} sets")
    n, k = int(engines), int(sets)
    validate_engine_count(n * k)
    return (n,) * k


def format_lz_sets(layout: Sequence[int]) -> str:
    return f"({layout[0]},{len(layout)})"


if __name__ == "__main__":
    try:
        layout = parse_lz_sets(sys.argv[1])
    except ValueError as error:
        sys.exit(str(error))
    print("_".join(map(str, layout)))
