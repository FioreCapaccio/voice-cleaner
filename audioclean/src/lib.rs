//! Funzioni C con cui Voice Cleaner usa il motore di AudioClean Pro (src/dsp.rs, preso dal progetto
//! AudioClean Pro). Un `Setup` contiene le impostazioni già calcolate, un `Chan` lo stato di un canale audio:
//! l'app crea un nuovo Setup quando cambi una manopola e lo passa al Chan a ogni blocco.

pub mod dsp;

use dsp::{Chan, Params, Setup, ALGOS};
use std::os::raw::c_char;

/// Parametri come li vede l'app (C): stesso significato e stessi intervalli del plug-in.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct AcParams {
    pub algorithm: i32,       // 0..7, vedi ac_algorithm_name
    pub input_gain_db: f32,   // -24..12
    pub output_gain_db: f32,  // -24..12
    pub broadband_mix: f32,   // 0..1
    pub band_mix: [f32; 4],   // 0..1
    pub cutoff: [f32; 3],     // Hz, 40..16000
    pub band_bypass: [i32; 4],
    pub band_state: [i32; 4], // 0 normale, 1 solo, 2 muto
    pub active_bands: i32,    // 1..4
    pub split_linear: i32,    // 0 efficiente, 1 fase lineare
    pub expert_eq: f32,       // 0..1
    pub expert_noise: f32,    // 0..1
    pub expert_reverb: f32,   // 0..1
    pub hf_transparency: f32, // 0..1
}

impl From<&Params> for AcParams {
    fn from(p: &Params) -> Self {
        AcParams {
            algorithm: p.algorithm as i32,
            input_gain_db: p.input_gain_db,
            output_gain_db: p.output_gain_db,
            broadband_mix: p.broadband_mix,
            band_mix: p.band_mix,
            cutoff: p.cutoff,
            band_bypass: p.band_bypass.map(|b| b as i32),
            band_state: p.band_state.map(|s| s as i32),
            active_bands: p.active_bands as i32,
            split_linear: p.split_linear as i32,
            expert_eq: p.expert_eq,
            expert_noise: p.expert_noise,
            expert_reverb: p.expert_reverb,
            hf_transparency: p.hf_transparency,
        }
    }
}

impl From<&AcParams> for Params {
    fn from(a: &AcParams) -> Self {
        Params {
            bypass: false, // l'acceso/spento lo decide l'app
            algorithm: (a.algorithm.max(0) as usize).min(ALGOS.len() - 1),
            input_gain_db: a.input_gain_db.clamp(-24.0, 12.0),
            output_gain_db: a.output_gain_db.clamp(-24.0, 12.0),
            broadband_mix: a.broadband_mix.clamp(0.0, 1.0),
            band_mix: a.band_mix.map(|m| m.clamp(0.0, 1.0)),
            cutoff: a.cutoff.map(|c| c.clamp(40.0, 16000.0)),
            band_bypass: a.band_bypass.map(|b| b != 0),
            band_state: a.band_state.map(|s| s.clamp(0, 2) as u8),
            active_bands: a.active_bands.clamp(1, 4) as usize,
            split_linear: a.split_linear != 0,
            expert_eq: a.expert_eq.clamp(0.0, 1.0),
            expert_noise: a.expert_noise.clamp(0.0, 1.0),
            expert_reverb: a.expert_reverb.clamp(0.0, 1.0),
            hf_transparency: a.hf_transparency.clamp(0.0, 1.0),
        }
    }
}

#[no_mangle]
pub extern "C" fn ac_default_params(out: *mut AcParams) {
    if let Some(out) = unsafe { out.as_mut() } {
        *out = AcParams::from(&Params::default());
    }
}

#[no_mangle]
pub extern "C" fn ac_setup_new(p: *const AcParams, sample_rate: f32) -> *mut Setup {
    let params = unsafe { p.as_ref() }.map(Params::from).unwrap_or_default();
    Box::into_raw(Box::new(Setup::new(&params, sample_rate)))
}

#[no_mangle]
pub extern "C" fn ac_setup_free(s: *mut Setup) {
    if !s.is_null() {
        drop(unsafe { Box::from_raw(s) });
    }
}

#[no_mangle]
pub extern "C" fn ac_setup_sample_rate(s: *const Setup) -> f32 {
    unsafe { s.as_ref() }.map(|s| s.sample_rate()).unwrap_or(0.0)
}

#[no_mangle]
pub extern "C" fn ac_chan_new(sample_rate: f32) -> *mut Chan {
    Box::into_raw(Box::new(Chan::new(sample_rate)))
}

#[no_mangle]
pub extern "C" fn ac_chan_free(c: *mut Chan) {
    if !c.is_null() {
        drop(unsafe { Box::from_raw(c) });
    }
}

/// Elabora `n` campioni sul posto. L'uscita è in ritardo di `ac_latency` campioni.
#[no_mangle]
pub extern "C" fn ac_chan_process(c: *mut Chan, s: *const Setup, data: *mut f32, n: usize) {
    let (Some(c), Some(s)) = (unsafe { c.as_mut() }, unsafe { s.as_ref() }) else { return };
    if data.is_null() {
        return;
    }
    for x in unsafe { std::slice::from_raw_parts_mut(data, n) } {
        *x = c.tick(*x, s);
    }
}

/// Numero di bande dello spettro (N/2 + 1).
#[no_mangle]
pub extern "C" fn ac_bins() -> usize {
    dsp::N / 2 + 1
}

/// Copia lo spettro per il disegno: potenza d'ingresso e guadagno applicato, `ac_bins()` valori ciascuno.
#[no_mangle]
pub extern "C" fn ac_chan_spectrum(c: *const Chan, power: *mut f32, mask: *mut f32) {
    let Some(c) = (unsafe { c.as_ref() }) else { return };
    let (ps, m) = c.spectrum();
    if !power.is_null() {
        unsafe { std::slice::from_raw_parts_mut(power, ps.len()) }.copy_from_slice(ps);
    }
    if !mask.is_null() {
        unsafe { std::slice::from_raw_parts_mut(mask, m.len()) }.copy_from_slice(m);
    }
}

/// Peso di ciascuna delle 4 bande alla frequenza `f` (somma 1): serve a disegnare le zone delle bande come nel plug-in.
#[no_mangle]
pub extern "C" fn ac_band_weights(p: *const AcParams, f: f32, out: *mut f32) {
    let (Some(p), false) = (unsafe { p.as_ref() }, out.is_null()) else { return };
    let w = dsp::band_weights(&Params::from(p), f);
    unsafe { std::slice::from_raw_parts_mut(out, 4) }.copy_from_slice(&w);
}

#[no_mangle]
pub extern "C" fn ac_latency(sample_rate: f32) -> usize {
    dsp::latency(sample_rate)
}

#[no_mangle]
pub extern "C" fn ac_algorithm_count() -> usize {
    ALGOS.len()
}

fn copy_text(text: &str, buf: *mut c_char, len: usize) {
    if buf.is_null() || len == 0 {
        return;
    }
    let bytes = text.as_bytes();
    let n = bytes.len().min(len - 1);
    let out = unsafe { std::slice::from_raw_parts_mut(buf as *mut u8, len) };
    out[..n].copy_from_slice(&bytes[..n]);
    out[n] = 0;
}

/// Nome dell'algoritmo `i` (es. "Massima") nel buffer, terminato da zero.
#[no_mangle]
pub extern "C" fn ac_algorithm_name(i: usize, buf: *mut c_char, len: usize) {
    copy_text(ALGOS.get(i).map(|a| a.0).unwrap_or(""), buf, len);
}

/// Descrizione dell'algoritmo `i` (per il suggerimento del pulsante).
#[no_mangle]
pub extern "C" fn ac_algorithm_info(i: usize, buf: *mut c_char, len: usize) {
    copy_text(ALGOS.get(i).map(|a| a.2).unwrap_or(""), buf, len);
}

#[cfg(test)]
mod tests {
    use super::*;

    // Le funzioni C devono dare esattamente lo stesso risultato del motore originale (dsp::process).
    #[test]
    fn ffi_matches_dsp_process() {
        let sr = 44100.0;
        let input = dsp::demo();
        for algorithm in [0usize, 3, 7] {
            let mut p = Params::default();
            p.algorithm = algorithm;
            p.expert_noise = 0.8;
            p.expert_reverb = 0.6;
            p.active_bands = 3;
            let reference = &dsp::process(&[input.clone()], sr, &p)[0];

            let ac = AcParams::from(&p);
            let setup = ac_setup_new(&ac, sr);
            let chan = ac_chan_new(sr);
            let lat = ac_latency(sr);
            let mut buf = input.clone();
            buf.extend(std::iter::repeat(0.0).take(lat));
            for block in buf.chunks_mut(256) {
                ac_chan_process(chan, setup, block.as_mut_ptr(), block.len());
            }
            ac_chan_free(chan);
            ac_setup_free(setup);

            let ours = &buf[lat..];
            assert_eq!(ours.len(), reference.len());
            let worst = ours.iter().zip(reference).map(|(a, b)| (a - b).abs()).fold(0.0f32, f32::max);
            assert!(worst < 1e-6, "algoritmo {algorithm}: differenza massima {worst}");
        }
    }
}
