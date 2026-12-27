"""Prepare downloaded ElevenLabs voice takes. No network or synthesis.

python tools/import_elevenlabs_radio.py path/to/elevenlabs-takes
The filenames are shown by --help. Output is PCM for SDL_mixer.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile
import wave

LINES = {
    "radio_he": "Frag out!",
    "radio_flash": "Flash out!",
    "radio_smoke": "Smoke out!",
    "radio_fire": "Incendiary out!",
    "radio_decoy": "Decoy out!",
    "round_t_win": "Terrorists win.",
    "round_ct_win": "Counter-terrorists win."
}
FILTERS = (
    "silenceremove=start_periods=1:start_duration=0.02:start_threshold=-50dB:start_silence=0.03,"
    "areverse,silenceremove=start_periods=1:start_duration=0.02:start_threshold=-48dB:start_silence=0.05,areverse,"
    "atempo={speed},highpass=f=280,lowpass=f=3600,acompressor=threshold=0.12:ratio=4:attack=6:release=65,"
    "loudnorm=I=-17:TP=-2:LRA=6,aresample=44100"
)


def main():
    cli = argparse.ArgumentParser(description=__doc__,
        epilog="\n".join(f"{key}.mp3    {text}" for key, text in LINES.items()),
        formatter_class=argparse.RawTextHelpFormatter)
    cli.add_argument("takes", type=Path, help="ElevenLabs MP3 or WAV folder")
    cli.add_argument("--output", type=Path,
                     default=Path(__file__).resolve().parents[1] / "assets/audio")
    cli.add_argument("--round-only", action="store_true", help="Import only the two team winner announcements")
    args = cli.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output) as work:
        for key in LINES:
            if args.round_only and not key.startswith("round_"):
                continue
            sources = [args.takes / (key + ext) for ext in (".wav", ".mp3")]
            source = next((f for f in sources if f.is_file()), None)
            if not source:
                cli.error(f"Missing take for {key}")
            target = Path(work) / ("voice_" + key + ".wav")
            subprocess.run(["ffmpeg", "-v", "error", "-nostdin", "-i", str(source),
                            "-vn", "-af", FILTERS.format(speed=1.12 if key.startswith("radio_") else 1.04),
                            "-ac", "1", "-ar", "44100",
                            "-c:a", "pcm_s16le", str(target)], check=True)
            with wave.open(str(target), "rb") as wav:
                duration = wav.getnframes() / wav.getframerate()
                if not .15 <= duration <= 2.4:
                    cli.error(f"{source.name} length {duration:.2f}s outside 0.15–2.4s")
                print(f"{target.name}  {duration:.2f}s")
        for target in Path(work).glob("voice_*.wav"):
            target.replace(args.output / target.name)


if __name__ == "__main__":
    main()

