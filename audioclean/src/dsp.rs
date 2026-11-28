use rustfft::{num_complex::Complex, FftPlanner};
use serde::{Deserialize, Serialize};

pub const N: usize = 2048;
pub const HOP: usize = 512;

/// (nome, gruppo, descrizione, moltiplicatore rumore, riverbero, EQ): scelte di questo progetto
pub const ALGOS: [(&str, &str, &str, f32, f32, f32); 8] = [
    ("Massima", "Riduzione", "La pulizia più forte, per dialoghi rumorosi e riverberanti", 1.0, 1.0, 1.0),
    ("Forte", "Riduzione", "Pulizia forte, più delicata sulle sibilanti", 0.9, 0.9, 1.0),
    ("Media", "Riduzione", "Pulizia equilibrata da studio", 0.8, 0.8, 0.9),
    ("Carattere", "Restauro", "Conserva di più il carattere originale", 0.5, 0.5, 0.8),
    ("Naturale 2", "Restauro", "Risultato naturale, riduzione leggera", 0.4, 0.4, 0.7),
    ("Naturale", "Restauro", "Il più naturale, minimo rischio di artefatti", 0.3, 0.3, 0.6),
    ("Solo EQ", "Restauro", "Ricostruisce solo l'equilibrio delle frequenze", 0.0, 0.0, 1.0),
    ("Neurale", "Riduzione", "Rumore tolto da una rete neurale (DeepFilterNet3, open source) + de-riverbero spettrale", 1.0, 1.0, 0.8),
];
/// Index of the algorithm that runs the neural network.
pub const NEURAL_ALGO: usize = 7;

#[derive(Clone, PartialEq, Serialize, Deserialize)]
pub struct Params {
    pub bypass: bool,
    pub algorithm: usize,
    pub input_gain_db: f32,
    pub output_gain_db: f32,
    pub broadband_mix: f32,
    pub band_mix: [f32; 4],
    pub cutoff: [f32; 3],
    pub band_bypass: [bool; 4],
    pub band_state: [u8; 4], // 0 none, 1 solo, 2 mute
    pub active_bands: usize,
    pub split_linear: bool,
    pub expert_eq: f32,
    pub expert_noise: f32,
    pub expert_reverb: f32,
    pub hf_transparency: f32,
}

impl Default for Params {
    fn default() -> Self {
        Self {
            bypass: false,
            algorithm: NEURAL_ALGO,
            input_gain_db: 0.0,
            output_gain_db: 0.0,
            broadband_mix: 1.0,
            band_mix: [1.0; 4],
            cutoff: [300.0, 2000.0, 7000.0],
            band_bypass: [false; 4],
            band_state: [0; 4],
            active_bands: 1,
            split_linear: false,
            expert_eq: 0.5,
            expert_noise: 1.0,
            expert_reverb: 0.5,
            hf_transparency: 0.5,
        }
    }
}

fn sigmoid(x: f32) -> f32 {
    1.0 / (1.0 + (-x).exp())
}

/// Weight of each of the 4 bands at frequency f (sums to 1).
pub fn band_weights(p: &Params, f: f32) -> [f32; 4] {
    let n = p.active_bands.clamp(1, 4);
    let steep = if p.split_linear { 8.0 } else { 3.0 };
    let mut u = [0.0f32; 5]; // u[i] = high-pass weight above cutoff i (1-based)
    let mut prev = 0.0f32;
    for i in 1..n {
        let c = p.cutoff[i - 1].max(prev + 20.0);
        prev = c;
        u[i] = sigmoid(steep * (f.max(1.0) / c).ln());
    }
    let mut w = [0.0f32; 4];
    for b in 0..n {
        let lo = if b == 0 { 1.0 } else { u[b] };
        let hi = if b + 1 < n { u[b + 1] } else { 0.0 };
        w[b] = (lo - hi).max(0.0);
    }
    w
}

fn db(x: f32) -> f32 {
    10f32.powf(x / 20.0)
}

/// Latency of the streaming processor in samples (reported to the host by the VST3).
/// Extra delay of the neural stage in host samples (network look-ahead, STFT, resampling).
pub fn neural_latency(sr: f32) -> usize {
    (NEURAL_LAT_48K * sr / 48000.0).round() as usize - 1 // measured with DeepFilterNet3: 1923 at 48 kHz
}
const NEURAL_LAT_48K: f32 = 1924.0;

/// Total latency: a sample is final only when the last overlapping STFT frame ends (up to N-1 samples
/// after it arrives), plus the neural stage. The same delay applies to every algorithm so it never changes.
pub fn latency(sr: f32) -> usize {
    N - 1 + neural_latency(sr)
}

/// Streaming Catmull-Rom resampler (`ratio` = input samples per output sample).
struct Rs {
    ratio: f64,
    h: [f32; 4],
    n: usize,
    next: f64,
}

impl Rs {
    fn new(ratio: f64) -> Self {
        Rs { ratio, h: [0.0; 4], n: 0, next: 0.0 }
    }
    fn push(&mut self, x: f32, out: &mut Vec<f32>) {
        self.h.rotate_left(1);
        self.h[3] = x;
        self.n += 1;
        // output at input position `next` needs inputs floor(next)-1 ..= floor(next)+2
        while self.n >= 3 && self.next.floor() as usize + 3 <= self.n {
            let t = (self.next - self.next.floor()) as f32;
            let [a, b, c, d] = self.h;
            out.push(b + 0.5 * t * (c - a + t * (2.0 * a - 5.0 * b + 4.0 * c - d + t * (3.0 * (b - c) + d - a))));
            self.next += self.ratio;
        }
    }
}

/// DeepFilterNet3 (open-source deep-filtering speech enhancement network, 48 kHz, 10 ms hop) wrapped for any host sample rate.
struct Neural {
    df: df::tract::DfTract,
    hop: usize,
    rs_in: Rs,
    rs_out: Rs,
    in48: Vec<f32>,
    out48: Vec<f32>,
    q: std::collections::VecDeque<f32>,
    tmp: Vec<f32>,
}

// SAFETY: tract's Rc handles all live inside this one DfTract and never escape it; the plug-in is only moved between host threads, never used from two at once.
unsafe impl Send for Neural {}

impl Neural {
    fn new(sr: f32) -> Option<Self> {
        let r = sr as f64 / 48000.0;
        let rp = df::tract::RuntimeParams::default_with_ch(1);
        let df = df::tract::DfTract::new(df::tract::DfParams::default(), &rp).ok()?;
        let hop = df.hop_size;
        Some(Neural {
            df,
            hop,
            rs_in: Rs::new(r),
            rs_out: Rs::new(1.0 / r),
            in48: Vec::with_capacity(hop),
            out48: vec![0.0; hop],
            q: std::iter::repeat(0.0).take(3).collect(), // margin against rounding when a hop isn't a whole number of host samples
            tmp: Vec::with_capacity(8),
        })
    }

    fn push(&mut self, x: f32) -> f32 {
        self.tmp.clear();
        self.rs_in.push(x, &mut self.tmp);
        for i in 0..self.tmp.len() {
            self.in48.push(self.tmp[i]);
            if self.in48.len() == self.hop {
                let hop = self.hop;
                let noisy = ndarray::ArrayView2::from_shape((1, hop), &self.in48).unwrap();
                let enh = ndarray::ArrayViewMut2::from_shape((1, hop), &mut self.out48).unwrap();
                if self.df.process(noisy, enh).is_err() {
                    self.out48.copy_from_slice(&self.in48);
                }
                self.in48.clear();
                // shortcut: allocates once per 10 ms hop; use a preallocated ring if profiling shows it
                let mut host = Vec::with_capacity(hop + 16);
                for v in &self.out48 {
                    self.rs_out.push(*v, &mut host);
                }
                self.q.extend(host);
            }
        }
        self.q.pop_front().unwrap_or(0.0)
    }
}

/// Everything derived from the parameters and sample rate (rebuilt when a parameter changes).
pub struct Setup {
    p: Params,
    sr: f32,
    gin: f32,
    gout: f32,
    neural: bool,
    any_solo: bool,
    weights: Vec<[f32; 4]>,
    eq_shape: Vec<f32>,
    noise: f32,
    reverb: f32,
    g_min_n: f32,
    g_min_r: f32,
    late_fac: f32,
}

const D: usize = 6;

impl Setup {
    pub fn new(p: &Params, sr: f32) -> Self {
        let (_, _, _, nm, rm, em) = ALGOS[p.algorithm.min(ALGOS.len() - 1)];
        let (noise, reverb, eq) = (p.expert_noise * nm, p.expert_reverb * rm, p.expert_eq * em);
        let bins = N / 2 + 1;
        let hf_keep = |f: f32| 1.0 - 0.8 * p.hf_transparency * sigmoid((f - 6000.0) / 1500.0);
        Setup {
            p: p.clone(),
            sr,
            neural: p.algorithm == NEURAL_ALGO,
            gin: db(p.input_gain_db),
            gout: db(p.output_gain_db),
            any_solo: (0..p.active_bands.clamp(1, 4)).any(|b| p.band_state[b] == 1),
            weights: (0..bins).map(|k| band_weights(p, k as f32 * sr / N as f32)).collect(),
            eq_shape: (0..bins)
                .map(|k| {
                    let f = k as f32 * sr / N as f32;
                    1.0 + (db(9.0 * eq * sigmoid((f - 3500.0) / 1200.0)) - 1.0) * hf_keep(f)
                })
                .collect(),
            // the network handles noise in neural mode; the spectral stage then only de-reverbs
            noise: if p.algorithm == NEURAL_ALGO { 0.0 } else { noise },
            reverb,
            g_min_n: db(-(10.0 + 30.0 * noise)),
            g_min_r: db(-(8.0 + 22.0 * reverb)),
            late_fac: 10f32.powf(-6.0 * (D * HOP) as f32 / sr / 0.9),
        }
    }
    pub fn params(&self) -> &Params {
        &self.p
    }
    pub fn sample_rate(&self) -> f32 {
        self.sr
    }
}

/// One audio channel of the streaming processor: one sample in, one sample out, LATENCY samples late.
pub struct Chan {
    fft: std::sync::Arc<dyn rustfft::Fft<f32>>,
    ifft: std::sync::Arc<dyn rustfft::Fft<f32>>,
    win: Vec<f32>,
    inbuf: Vec<f32>, // last N input samples, oldest first
    acc: Vec<f32>,   // overlap-add accumulator, index 0 = oldest unfinished sample
    out: std::collections::VecDeque<f32>,
    delay: std::collections::VecDeque<f32>, // bypass path, same latency
    nl_delay: std::collections::VecDeque<f32>, // dry path alongside the neural stage
    neural: Option<Neural>,
    buf: Vec<Complex<f32>>,
    ps: Vec<f32>,
    nz: Vec<f32>,
    nsm: Vec<f32>,
    g_prev: Vec<f32>,
    hist: Vec<Vec<f32>>,
    mask: Vec<f32>,
    late: Vec<f32>,
    count: usize,
    t: usize,
}

impl Chan {
    /// Plug-in constructor: loads the network up front so switching algorithm never allocates on the audio thread.
    pub fn new(sr: f32) -> Self {
        Self::with_neural(sr, true)
    }

    pub fn with_neural(sr: f32, neural: bool) -> Self {
        let mut planner = FftPlanner::<f32>::new();
        let bins = N / 2 + 1;
        Chan {
            fft: planner.plan_fft_forward(N),
            ifft: planner.plan_fft_inverse(N),
            win: (0..N).map(|i| (std::f32::consts::PI * (i as f32 + 0.5) / N as f32).sin()).collect(),
            inbuf: vec![0.0; N],
            acc: vec![0.0; N],
            out: std::collections::VecDeque::with_capacity(N + HOP),
            delay: std::iter::repeat(0.0).take(latency(sr)).collect(),
            nl_delay: std::iter::repeat(0.0).take(neural_latency(sr)).collect(),
            // if the model can't load the neural stage is skipped (audio passes through unprocessed by it)
            neural: if neural { Neural::new(sr) } else { None },
            buf: vec![Complex::new(0.0, 0.0); N],
            ps: vec![0.0; bins],
            nz: vec![0.0; bins],
            nsm: vec![0.0; bins],
            g_prev: vec![1.0; bins],
            hist: vec![vec![0.0; bins]; D],
            mask: vec![1.0; bins],
            late: vec![0.0; bins],
            count: 0,
            t: 0,
        }
    }

    /// Smoothed input power per bin and the last applied gain mask (for the plug-in's spectrum display).
    pub fn spectrum(&self) -> (&[f32], &[f32]) {
        (&self.ps, &self.mask)
    }

    pub fn tick(&mut self, x: f32, s: &Setup) -> f32 {
        let xin = x * s.gin;
        self.delay.push_back(xin);
        let delayed = self.delay.pop_front().unwrap_or(0.0);
        // keep the analysis running while bypassed so switching is click-free
        self.nl_delay.push_back(xin);
        let dry = self.nl_delay.pop_front().unwrap_or(0.0);
        let stage = if let (true, Some(net)) = (s.neural, self.neural.as_mut()) {
            let wet = net.push(xin);
            let a = s.p.expert_noise; // neural noise suppression amount = dry/wet of the network
            dry * (1.0 - a) + wet * a
        } else {
            dry
        };
        self.inbuf.copy_within(1.., 0);
        self.inbuf[N - 1] = stage;
        self.count += 1;
        if self.count % HOP == 0 {
            self.frame(s);
        }
        let y = self.out.pop_front().unwrap_or(0.0);
        let y = if s.p.bypass { delayed } else { y };
        (y * s.gout).clamp(-1.5, 1.5)
    }

    fn frame(&mut self, s: &Setup) {
        let bins = N / 2 + 1;
        for i in 0..N {
            self.buf[i] = Complex::new(self.inbuf[i] * self.win[i], 0.0);
        }
        self.fft.process(&mut self.buf);
        let t = self.t;
        for k in 0..bins {
            let pw = self.buf[k].norm_sqr() + 1e-12;
            self.ps[k] = if t == 0 { pw } else { 0.6 * self.ps[k] + 0.4 * pw };
            // noise floor = running minimum of a ~10-frame average (slowly allowed to rise)
            self.nsm[k] = if t == 0 { pw } else { 0.9 * self.nsm[k] + 0.1 * pw };
            self.nz[k] = if t < 10 { self.nsm[k] } else { self.nsm[k].min(self.nz[k] * 1.003) };
        }
        for k in 0..bins {
            self.late[k] = self.hist[t % D][k] * s.late_fac;
        }
        self.hist[t % D].copy_from_slice(&self.ps);
        let p = &s.p;
        let nb = p.active_bands.clamp(1, 4);
        for k in 0..bins {
            // amplitude gains: spectral subtraction of the noise floor and of the estimated late reverb
            let hn = if s.noise > 0.0 {
                (1.0 - (1.0 + 2.0 * s.noise) * 1.4 * self.nz[k] / self.ps[k]).max(0.0).sqrt().max(s.g_min_n)
            } else {
                1.0
            };
            let hr = if s.reverb > 0.0 && t >= D {
                // only a decaying signal (power clearly below what it was D frames ago) is treated as reverb tail
                let w = ((0.9 - self.ps[k] * s.late_fac / self.late[k].max(1e-20)) / 0.3).clamp(0.0, 1.0);
                (1.0 - w * (1.5 + 2.5 * s.reverb) * self.late[k] / self.ps[k]).max(0.0).sqrt().max(s.g_min_r)
            } else {
                1.0
            };
            let g = (hn * hr).clamp(0.0, 1.0);
            let gp = self.g_prev[k];
            self.g_prev[k] = if g > gp { 0.4 * gp + 0.6 * g } else { 0.7 * gp + 0.3 * g };
        }
        for k in 0..bins {
            // smoothing the gain across neighbouring bins avoids the "musical noise" / metallic ring of isolated bins
            let (lo, hi) = (self.g_prev[k.saturating_sub(1)], self.g_prev[(k + 1).min(bins - 1)]);
            let h = 0.25 * (lo + hi) * s.eq_shape[k] + 0.5 * self.g_prev[k] * s.eq_shape[k];
            let mut m = 0.0;
            for b in 0..nb {
                let audible = match p.band_state[b] {
                    2 => 0.0,
                    1 => 1.0,
                    _ => if s.any_solo { 0.0 } else { 1.0 },
                };
                let mix = if p.band_bypass[b] { 0.0 } else { p.band_mix[b] };
                m += s.weights[k][b] * audible * (mix * h + (1.0 - mix));
            }
            self.mask[k] = p.broadband_mix * m + (1.0 - p.broadband_mix);
        }
        for k in 0..bins {
            self.buf[k] *= self.mask[k];
            if k > 0 && k < N / 2 {
                self.buf[N - k] = self.buf[k].conj();
            }
        }
        self.ifft.process(&mut self.buf);
        for i in 0..N {
            self.acc[i] += self.buf[i].re / N as f32 * self.win[i] * 0.5;
        }
        self.out.extend(self.acc[..HOP].iter().copied());
        self.acc.copy_within(HOP.., 0);
        for v in &mut self.acc[N - HOP..] {
            *v = 0.0;
        }
        self.t += 1;
    }
}

/// Offline spectral restoration (same engine as the plug-in): noise reduction, de-reverb, EQ rebuild, 4-band mix/solo/mute.
pub fn process(input: &[Vec<f32>], sr: f32, p: &Params) -> Vec<Vec<f32>> {
    let s = Setup::new(p, sr);
    input
        .iter()
        .map(|ch| {
            let lat = latency(sr);
            let mut c = Chan::with_neural(sr, s.neural);
            let tail = std::iter::repeat(0.0f32).take(lat);
            ch.iter().copied().chain(tail).map(|x| c.tick(x, &s)).skip(lat).collect()
        })
        .collect()
}

/// Built-in clean speech sample (synthetic voice, 44.1 kHz mono).
pub fn demo_clean() -> Vec<f32> {
    let mut r = hound::WavReader::new(std::io::Cursor::new(&include_bytes!("../assets/demo_speech.wav")[..])).expect("demo wav");
    r.samples::<i16>().map(|s| s.unwrap_or(0) as f32 / 32768.0).collect()
}

/// Demo clip for the app: the clean sample made noisy and reverberant so there is something to restore.
pub fn demo() -> Vec<f32> {
    let clean = demo_clean();
    let mut seed = 12345u32;
    let mut rnd = move || {
        seed = seed.wrapping_mul(1664525).wrapping_add(1013904223);
        (seed >> 8) as f32 / 8388608.0 - 1.0
    };
    let delays = [1557usize, 1617, 1491, 1422];
    let mut combs: Vec<Vec<f32>> = delays.iter().map(|d| vec![0.0; *d]).collect();
    clean
        .iter()
        .enumerate()
        .map(|(i, &s)| {
            let mut r = 0.0;
            for (c, d) in combs.iter_mut().zip(delays) {
                let v = c[i % d];
                c[i % d] = s + 0.8 * v;
                r += v;
            }
            s + 0.1 * r + 0.02 * rnd()
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    /// (pause dB in -> out, speech dB in -> out), windows picked from the quietest/loudest 0.3 s of the clean clip.
    fn measure(noisy: &[f32], out: &[f32], clean: &[f32], sr: f32) -> (f32, f32, f32, f32) {
        let w = (sr * 0.3) as usize;
        let rms = |v: &[f32], s: usize| 10.0 * (v[s..s + w].iter().map(|q| q * q).sum::<f32>() / w as f32 + 1e-12).log10();
        let (mut pause, mut loud) = ((f32::MAX, 0), (f32::MIN, 0));
        for s in (w..clean.len() - 2 * w).step_by(w / 2) {
            let e = rms(clean, s);
            if e < pause.0 { pause = (e, s) }
            if e > loud.0 { loud = (e, s) }
        }
        (rms(noisy, pause.1), rms(out, pause.1), rms(noisy, loud.1), rms(out, loud.1))
    }

    #[test]
    fn neutral_settings_pass_audio_through_aligned() {
        let p = Params { algorithm: 0, expert_eq: 0.0, expert_noise: 0.0, expert_reverb: 0.0, ..Params::default() };
        let x: Vec<f32> = (0..20000).map(|i| (i as f32 * 0.05).sin() * 0.5).collect();
        let y = process(&[x.clone()], 44100.0, &p).remove(0);
        let err = x.iter().zip(&y).skip(4000).map(|(a, b)| (a - b).abs()).fold(0.0, f32::max);
        assert!(err < 0.01, "max error {err}");
    }

    #[test]
    fn spectral_algorithm_reduces_noise_and_keeps_speech() {
        let (clean, noisy) = (demo_clean(), demo());
        let p = Params { algorithm: 0, expert_noise: 1.0, expert_reverb: 0.5, expert_eq: 0.0, ..Params::default() };
        let out = process(&[noisy.clone()], 44100.0, &p).remove(0);
        let (pi, po, si, so) = measure(&noisy, &out, &clean, 44100.0);
        println!("spectral: pause {pi:.1} -> {po:.1} dB, speech {si:.1} -> {so:.1} dB");
        assert!(po < pi - 4.0 && so > si - 4.0);
    }

    /// Runs the DeepFilterNet3 network end to end (slow in debug builds).
    #[test]
    fn neural_algorithm_reduces_noise_and_keeps_speech() {
        let (clean, noisy) = (demo_clean(), demo());
        let p = Params { algorithm: NEURAL_ALGO, expert_noise: 1.0, expert_reverb: 0.0, expert_eq: 0.0, ..Params::default() };
        let out = process(&[noisy.clone()], 44100.0, &p).remove(0);
        let (pi, po, si, so) = measure(&noisy, &out, &clean, 44100.0);
        println!("neural: pause {pi:.1} -> {po:.1} dB, speech {si:.1} -> {so:.1} dB");
        assert!(po < pi - 6.0 && so > si - 6.0);
    }

    /// The network path must come out where the dry path does (+-2 samples).
    #[test]
    fn neural_stage_delay_matches_dry_path() {
        for sr in [48000.0f32, 44100.0] {
            let x = demo_clean();
            let x: Vec<f32> = if sr == 44100.0 { x } else { (0..x.len() * 48 / 44).map(|i| x[(i * 44 / 48).min(x.len() - 1)]).collect() };
            let mut nn = Neural::new(sr).expect("model");
            let y: Vec<f32> = x.iter().map(|&v| nn.push(v)).collect();
            let (mut best, mut lag) = (f32::MIN, 0);
            for l in 0..2500i32 {
                let c: f32 = (sr as usize..x.len() - 10).map(|i| y[i] * x[(i as i32 - l) as usize]).sum();
                if c > best { best = c; lag = l; }
            }
            assert!((lag - neural_latency(sr) as i32).abs() <= 2, "sr {sr}: measured {lag}, assumed {}", neural_latency(sr));
        }
    }
}
