"""Compare final PipelineStats snapshots from two application stderr logs."""
import argparse
import json


def flatten(obj, prefix=""):
    for key, value in obj.items():
        if isinstance(value, dict):
            yield from flatten(value, prefix + key + ".")
        elif type(value) in (int, float):
            yield prefix + key, value


def read_final(path):
    result = None
    with open(path, encoding="utf-8", errors="replace") as stream:
        for line in stream:
            _, marker, data = line.partition("PipelineStats {")
            if not marker:
                continue
            snapshot, _ = json.JSONDecoder().raw_decode("{" + data)
            if snapshot.get("final"):
                if result is not None:
                    raise ValueError(f"{path}: multiple runs, provide one run per file")
                result = dict(flatten(snapshot))
    if not result:
        raise ValueError(f"{path}: no final PipelineStats snapshot")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before")
    parser.add_argument("after")
    args = parser.parse_args()
    try:
        before, after = map(read_final, (args.before, args.after))
    except (OSError, ValueError) as error:
        parser.error(str(error))
    if before.keys() != after.keys():
        parser.error("incompatible metric sets")
    print(f"{'metric':36} {'before':>14} {'after':>14} {'change':>10}")
    for key, a in before.items():
        b = after[key]
        if a == b == 0:
            continue
        change = f"{b / a - 1:+.2%}" if a else "n/a"
        print(f"{key:36} {a:14,.3f} {b:14,.3f} {change:>10}")


if __name__ == "__main__":
    main()
