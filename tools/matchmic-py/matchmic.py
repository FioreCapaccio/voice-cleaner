"""Porta registrazioni di microfoni diversi allo stesso suono: pulizia, timbro e livello."""
import json
import subprocess
from pathlib import Path

import numpy as np
from mlx_audio.sts.models.deepfilternet import DeepFilterNetModel
from scipy.ndimage import uniform_filter1d
from scipy.signal import fftconvolve, stft

SR = 48000  # frequenza nativa di DeepFilterNet
NFFT = 4096
_dfn = None


def read(path):
    """Qualsiasi formato letto da ffmpeg -> mono float32 a 48 kHz."""
    done = subprocess.run(
        ["ffmpeg", "-v", "error", "-i", path, "-ac", "1", "-ar", str(SR), "-f", "f32le", "-"],
        capture_output=True,
    )
    if done.returncode:
        # di tutto l'output di ffmpeg interessa solo l'ultima riga (la causa): il resto è rumore
        lines = done.stderr.decode(errors="replace").strip().splitlines()
        raise ValueError(f"file non leggibile ({lines[-1] if lines else 'errore sconosciuto'})")
    audio = np.frombuffer(done.stdout, np.float32)
    if audio.size < SR:
        raise ValueError("registrazione troppo corta (meno di 1 secondo)")
    return audio


def denoise(audio):
    global _dfn
    _dfn = _dfn or DeepFilterNetModel.from_pretrained(version=3)
    return np.asarray(_dfn.enhance_array(audio), np.float32)


def ltas(audio):
    """Spettro medio (potenza) dei soli frame di parlato, cioè quelli sopra la mediana di energia."""
    _, _, z = stft(audio, SR, nperseg=NFFT)
    p = np.abs(z) ** 2
    energy = p.sum(axis=0)
    return p[:, energy > np.median(energy)].mean(axis=1) + 1e-12


def smooth_db(db):
    """Media su ~mezza ottava, a tre fasce di larghezza crescente: livella il timbro del microfono ma lascia
    il carattere della voce (formanti, armoniche), che sono più fini."""
    out = np.empty_like(db)
    n = len(db)
    for lo, hi, w in [(0, 32, 5), (32, 256, 31), (256, n, 81)]:
        out[lo:hi] = uniform_filter1d(db, w, mode="nearest")[lo:hi]
    return out


def match_curve(own, target, max_db=6.0):
    freqs = np.fft.rfftfreq(NFFT, 1 / SR)
    gain = smooth_db(10 * np.log10(target / own))
    gain = np.clip(gain, -max_db, max_db)
    gain[(freqs < 80) | (freqs > 16000)] = 0  # sotto 80 Hz ci pensa l'high-pass, sopra 16 kHz non c'è parlato utile
    return 10 ** (gain / 20)


def apply_curve(audio, gain):
    fir = np.fft.fftshift(np.fft.irfft(gain, NFFT)) * np.hanning(NFFT)  # fase lineare, nessuna colorazione di fase
    return fftconvolve(audio, fir, mode="same").astype(np.float32)


def ffmpeg_filter(audio, chain):
    done = subprocess.run(
        ["ffmpeg", "-nostats", "-f", "f32le", "-ar", str(SR), "-ac", "1", "-i", "-", "-af", chain,
         "-ar", str(SR), "-f", "f32le", "-"],
        input=audio.tobytes(), capture_output=True, check=True,
    )
    return np.frombuffer(done.stdout, np.float32), done.stderr.decode(errors="replace")


def lufs(audio, chain="anull"):
    """Loudness integrato (LUFS) di `audio` dopo `chain`, misurato col filtro loudnorm di ffmpeg."""
    log = ffmpeg_filter(audio, f"{chain},loudnorm=I=-16:print_format=json")[1]
    return float(json.loads(log[log.rindex("{"): log.rindex("}") + 1])["input_i"])


def master_to(audio, target):
    """High-pass e livello esattamente a `target` LUFS: guadagno misurato, poi limiter a -1 dBFS per i picchi.
    (loudnorm in modalità lineare non basta: il parlato ha picchi alti e si ferma sotto il livello chiesto.)"""
    gain = target - lufs(audio, "highpass=f=80")
    return ffmpeg_filter(audio, f"highpass=f=80,volume={gain}dB,alimiter=limit=0.891:attack=5:release=50:level=0")[0]


def match_to_reference(ref_path, target_paths, max_db=6.0, progress=lambda msg: None):
    """Porta ogni registrazione di `target_paths` al suono di quella pulita `ref_path`: pulizia dal rumore,
    timbro verso quello della sorgente, stesso loudness. La sorgente non viene modificata né denoisata.
    Generatore: restituisce (percorso, audio) man mano che ogni file è pronto; se un file non si può
    elaborare restituisce (percorso, eccezione) e prosegue con gli altri."""
    progress("Analisi della sorgente")
    ref = read(ref_path)
    ref_ltas, ref_lufs = ltas(ref), lufs(ref)
    for i, path in enumerate(target_paths, 1):
        name = Path(path).name
        try:
            progress(f"{i}/{len(target_paths)}  {name}: pulizia dal rumore")
            x = denoise(read(path))
            progress(f"{i}/{len(target_paths)}  {name}: timbro e livello")
            x = apply_curve(x, match_curve(ltas(x), ref_ltas, max_db))
            result = master_to(x, ref_lufs)
        except Exception as e:
            result = e
        yield path, result


if __name__ == "__main__":
    # self-check: stessa voce sintetica passata da due "microfoni" molto diversi -> gli spettri devono avvicinarsi
    rng = np.random.default_rng(0)
    t = np.arange(SR * 4) / SR
    voice = sum(np.sin(2 * np.pi * f * t) / k for k, f in enumerate(range(120, 4000, 120), 1)) * (np.sin(2 * np.pi * 3 * t) > -0.3)
    voice = (voice / np.abs(voice).max()).astype(np.float32)
    mic1 = voice + 0.01 * rng.standard_normal(voice.size).astype(np.float32)
    mic2 = fftconvolve(voice, np.fft.irfft(np.linspace(1.0, 0.1, NFFT // 2 + 1)), "same").astype(np.float32)
    dist = lambda x, y: np.abs(10 * np.log10(ltas(x)[40:1500]) - 10 * np.log10(ltas(y)[40:1500])).mean()
    before = dist(mic1, mic2)
    la, lb = ltas(mic1), ltas(mic2)
    tg = np.sqrt(la * lb)
    after = dist(apply_curve(mic1, match_curve(la, tg)), apply_curve(mic2, match_curve(lb, tg)))
    print(f"distanza spettrale media: {before:.1f} dB -> {after:.1f} dB")
    assert after < before / 2
