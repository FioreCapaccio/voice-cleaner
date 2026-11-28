"""CLI del motore Match Mic, lanciata da Voice Cleaner.

Uso: run.py CARTELLA_OUTPUT MAX_DB SORGENTE FILE [FILE ...]
Ogni FILE viene portato al suono della SORGENTE pulita (che non viene toccata).
Protocollo su stdout, una riga per evento:
  PROGRESS:<testo>        avanzamento
  WARN:<nome>: <motivo>   un file è stato saltato, gli altri proseguono
  RESULT:<file>\t<file>   file prodotti (separati da tab)
  ERROR:<testo>           errore fatale, exit code 1
"""
import sys
from pathlib import Path

import soundfile as sf

import matchmic


def unique(path):
    n, p = 1, path
    while p.exists():
        n += 1
        p = path.with_name(f"{path.stem}_{n}{path.suffix}")
    return p


def say(kind, text):
    print(f"{kind}:{text}", flush=True)


def main(out_dir, max_db, ref, *targets):
    if not targets:
        raise ValueError("Nessun file da elaborare.")
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    done = []
    for src, audio in matchmic.match_to_reference(ref, targets, float(max_db), lambda m: say("PROGRESS", m)):
        if isinstance(audio, Exception):
            say("WARN", f"{Path(src).name}: {audio}")
            continue
        p = unique(out_dir / f"{Path(src).stem}_matched.wav")
        sf.write(p, audio, matchmic.SR, subtype="PCM_24")
        done.append(str(p))
    if not done:
        raise ValueError("Nessun file elaborato.")
    say("RESULT", "\t".join(done))


if __name__ == "__main__":
    try:
        main(*sys.argv[1:])
    except Exception as e:  # tutto quello che sale va mostrato all'utente, non perso
        say("ERROR", str(e) or type(e).__name__)
        sys.exit(1)
