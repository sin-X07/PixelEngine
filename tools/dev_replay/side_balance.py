"""Run from a build directory containing side_balance and assets/."""
import argparse
import concurrent.futures
import csv
import itertools
import pathlib
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("out", type=pathlib.Path)
parser.add_argument("--workers", type=int, default=8)
maps = ("dust_2", "mirage", "ancient_ruins")
parser.add_argument("--map", choices=maps)
parser.add_argument("--target", type=int, choices=(5, 13))
args = parser.parse_args()
base = args.out
base.mkdir(parents=True, exist_ok=True)
exe = pathlib.Path("side_balance").resolve()
jobs = list(itertools.product(range(1, 11), [args.map] if args.map else maps,
                              [args.target] if args.target else [13, 5], ["T", "CT"]))


def run(job):
    seed, map_id, target, side = job
    path = base / f"{map_id}-{target}-{seed}-{side}.csv"
    subprocess.run([str(exe), map_id, str(seed), side, str(target), str(path)],
                   check=True, stdout=subprocess.DEVNULL,
                   creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    with path.open() as f:
        return list(csv.DictReader(f))


with concurrent.futures.ThreadPoolExecutor(max_workers=args.workers) as pool:
    rounds = []
    for future in concurrent.futures.as_completed([pool.submit(run, j) for j in jobs]):
        rounds.extend(future.result())
rounds.sort(key=lambda r: (r["map"], int(r["target"]), int(r["seed"]), r["start"], int(r["round"])))
with (base / "rounds.csv").open("w", newline="") as f:
    w = csv.DictWriter(f, fieldnames=rounds[0])
    w.writeheader()
    w.writerows(rounds)
for key, group in itertools.groupby(rounds, lambda r: (r["map"], r["target"])):
    rows = list(group)
    plant = [r for r in rows if int(r["plant"])]
    print(*key, len(rows), "T", sum(r["winner"] == "T" for r in rows),
          "first T/CT", *(sum(r["first"] == t for r in rows) for t in ("T", "CT")),
          "plant", len(plant), "won", sum(r["winner"] == "T" for r in plant),
          "timeout", sum(int(r["timeout"]) for r in rows),
          "mean", round(sum(float(r["live_seconds"]) for r in rows)/len(rows), 1))
