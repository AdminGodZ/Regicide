"""Run one fixed training recipe, then compare its integer export to the release engine."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[2]
TRAINER = ROOT / "tools/nnue"
N9A = "297a1eddca7106b93969c942705e6c2c53e9ae9f7e8812fc07f213d10e088b01"
BASE = "gen1 gen1b gen1c gen2a gen2b gen3a gen3b gen3c gen3d gen4a".split()


def sha(path):
    digest = hashlib.sha256()
    with path.open("rb") as data:
        for part in iter(lambda: data.read(4 << 20), b""):
            digest.update(part)
    return digest.hexdigest()


def run(args):
    builtin = ROOT / "src/weights/net.bin"
    if sha(builtin) != N9A:
        raise ValueError("unexpected initial net")
    base = [args.truth / f"{stem}_n10k_e2f.bin" for stem in BASE]
    large = [args.truth / "gen5a_n50k_e2f.bin"] + [
        args.truth / f"e5_n9a/gen6{side}_n50k_egdb_dedup.bin" for side in "ab"]
    data = base + large * 3
    # The file list also acts as a sampling weight. Every copy has the same train/validation cut.
    if not args.fresh.stat().st_size:
        raise ValueError("empty new training file")
    copies = min(64, max(1, round(sum(f.stat().st_size for f in data) / (12 * args.fresh.stat().st_size))))
    data.extend([args.fresh] * copies)
    manifest = {}
    for path in dict.fromkeys(data):
        if path.stat().st_size % 16 or not path.stat().st_size:
            raise ValueError(f"incomplete data {path}")
        manifest[path.name] = dict(records=path.stat().st_size // 16, copies=data.count(path), sha256=sha(path))
    if len(manifest) != len(set(data)):
        raise ValueError("duplicate input filename")

    warm = args.recipe == "n10a"
    epochs = 8 if warm else 40
    options = ["--device", "cuda", "--threads", "1", "--loader-threads", "1", "--compile", "--arch", "v1",
               "--ft", "1024", "--l1", "32", "--l2", "32", "--buckets", "8", "--epochs", str(epochs),
               "--min-pieces", "2", "--groups", "2,9", "--group-weights", "1,9", "--batch", "16384",
               "--epoch-size", "60000000" if warm else "100000000", "--k", "102.39766405914318",
               "--lambda", "0.5", "--valid-frac", "0.02", "--valid-max", "1000000", "--warmup", "200",
               "--wd", "0.01", "--lr", "0.00012" if warm else "0.001", "--lr-final", "0.000002" if warm else "0.00001",
               "--seed", "101" if warm else "102", "--qat-epochs", "3" if warm else "2"]
    if warm:
        options.extend(["--init-net", str(builtin)])
    out = args.out
    out.mkdir(parents=True, exist_ok=False)
    (out / "inputs.json").write_text(json.dumps(dict(data=manifest, args=options), indent=2) + "\n")
    for path in data:
        options.extend(["--data", str(path)])
    subprocess.run([sys.executable, "-u", TRAINER / "train.py", "--out", out, *options], check=True)
    published = out / f"net_e{epochs:03}.nnue"
    checkpoint = out / f"ckpt_e{epochs:03}.pt"
    exported = out / "export.nnue"
    subprocess.run([sys.executable, "-u", TRAINER / "check_export.py", "--engine", args.engine,
                    "--checkpoint", checkpoint, "--data", args.fresh, "--net", exported, "--n", "8192"], check=True)
    if exported.read_bytes() != published.read_bytes():
        raise ValueError("final epoch and checkpoint exports differ")
    (out / "verified.sha256").write_text(f"{sha(published)}  {published.name}\n", encoding="ascii")
    print("verified", args.recipe, sha(published), published)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("recipe", choices=["n10a", "n10b"])
    parser.add_argument("--truth", type=Path, required=True)
    parser.add_argument("--fresh", type=Path, required=True)
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    run(parser.parse_args())
