"""Voice Designer locale (solo Mac Apple Silicon: usa MLX): descrivi una voce, generala, salvala come profilo."""
import json
import random
import re
from pathlib import Path

import gradio as gr
import mlx.core as mx
import numpy as np

from mlx_audio.tts.utils import load_model

MODEL = "mlx-community/Qwen3-TTS-12Hz-1.7B-VoiceDesign-bf16"
PROFILES = Path(__file__).parent / "profiles"
PROFILES.mkdir(exist_ok=True)
LANGS = ["italian", "english", "german", "french", "spanish", "portuguese", "russian", "japanese", "korean", "chinese"]
# Il modello segue il genere in modo affidabile solo se detto in inglese (misurato: con descrizioni solo
# in italiano il tono oscilla tra voce maschile e femminile), quindi il genere è un menu che antepone una frase inglese.
GENDERS = {
    "Libero": "",
    "Uomo": "A male voice, adult man, low-pitched. ",
    "Donna": "A female voice, adult woman, higher-pitched. ",
}

model = load_model(MODEL)


def profile_names():
    return sorted(p.stem for p in PROFILES.glob("*.json"))


def generate(description, gender, language, text, seed):
    if not description.strip() or not text.strip():
        raise gr.Error("Servono sia la descrizione della voce sia il testo.")
    # shortcut: il seed fisso rende la voce stabile solo per descrizioni uguali; per identità
    # identica su testi diversi serve clonare un campione con il modello Base.
    seed = int(seed) if seed else random.randrange(1, 2**31)
    mx.random.seed(seed)
    parts = model.generate_voice_design(text=text, instruct=GENDERS[gender] + description, language=language)
    return (model.sample_rate, np.concatenate([np.array(r.audio) for r in parts])), seed


def save(name, description, gender, language, seed):
    name = re.sub(r"[^\w\- ]", "", name).strip()
    if not name or not seed:
        raise gr.Error("Genera una voce e dai un nome al profilo.")
    (PROFILES / f"{name}.json").write_text(
        json.dumps({"description": description, "gender": gender, "language": language, "seed": int(seed)},
                   ensure_ascii=False, indent=1)
    )
    return gr.Dropdown(choices=profile_names(), value=name)


def load(name):
    if not name:
        return [gr.skip()] * 5
    p = json.loads((PROFILES / f"{name}.json").read_text())
    return p["description"], p.get("gender", "Libero"), p["language"], p["seed"], name


with gr.Blocks(title="Voice Designer locale") as ui:
    with gr.Tab("Voice Designer"):
        gr.Markdown("Descrivi la voce (età, tono, accento, ritmo; **meglio in inglese**), scegli il genere, scrivi un testo.")
        with gr.Row():
            profile = gr.Dropdown(profile_names(), label="Profili salvati", scale=3)
            gender = gr.Dropdown(list(GENDERS), value="Libero", label="Genere", scale=1)
            language = gr.Dropdown(LANGS, value="italian", label="Lingua", scale=1)
        description = gr.Textbox(label="Descrizione della voce", lines=2,
                                 placeholder="Calm, deep voice, speaks slowly, warm tone")
        text = gr.Textbox(label="Testo da leggere", lines=3, value="Buongiorno, questa è una prova della mia nuova voce.")
        seed = gr.Number(label="Seed (vuoto = casuale)", precision=0)
        out = gr.Audio(label="Risultato", type="numpy")
        go = gr.Button("Generate", variant="primary")
        with gr.Row():
            name = gr.Textbox(label="Nome profilo", scale=3)
            keep = gr.Button("Salva profilo", scale=1)

        go.click(generate, [description, gender, language, text, seed], [out, seed])
        keep.click(save, [name, description, gender, language, seed], profile)
        profile.change(load, profile, [description, gender, language, seed, name])
        ui.load(lambda: gr.Dropdown(choices=profile_names()), None, profile)

ui.launch(server_name="127.0.0.1", inbrowser=False)
