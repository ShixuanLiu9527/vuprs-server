# bf-sim - BeamEdge beamforming simulation

Python simulation of the BeamEdge broadband beamforming chain: a virtual 3-D
scene, the server-side covariance/weight stage, the FPGA pre-delay and causal
FIR filter bank, and the spatial scan.

## Quick start

```bash
# Windows
..\..\.venv\Scripts\python.exe -m pip install -r requirements.txt
..\..\.venv\Scripts\python.exe main.py

# Linux / macOS
../../.venv/bin/python -m pip install -r requirements.txt
../../.venv/bin/python main.py
```

`main.py` reads `../../configs/hybrid_default_config.json`,
`../../configs/fir_config.json` and `../../configs/array_config.json`.  The scene
uses 2 mm maximum microphone position errors; DCRCB uses a 2 mm steering-error
radius by default.  Each run draws a random source direction, three directional
noise sources (at least 30 deg apart) and an eight-plane-wave diffuse field;
pass `--seed` to reproduce a run, and `--source-alt`, `--source-az`,
`--interferer-alt`, `--interferer-az`, `--interferer-count`,
`--diffuse-noise-rms`, `--diffuse-wave-count` to control them.

## Model

Let $M$ be the microphone count, $\mathbf{p}_m\in\mathbb{R}^3$ the element
positions, $c$ the wave velocity, $\theta$ the altitude, $\phi$ the azimuth,
$f_s$ the sampling frequency, $T_s=1/f_s$, $N$ the frame length and $L$ the FIR
length.

### Steering

$$
\mathbf{u}(\theta,\phi)=
\begin{bmatrix}
\cos\theta\sin\phi\\
\cos\theta\cos\phi\\
\sin\theta
\end{bmatrix},
\qquad
\tau_m(\theta,\phi)=-\frac{\mathbf{p}_m\cdot\mathbf{u}(\theta,\phi)}{c},
$$

$$
\mathbf{a}(f;\theta,\phi)=
\begin{bmatrix}
e^{-j2\pi f\tau_1} & \cdots & e^{-j2\pi f\tau_M}
\end{bmatrix}^{T}.
$$

### Virtual scene

A point source at $\mathbf{p}_s=R_s\mathbf{u}(\theta_s,\phi_s)$ produces

$$
x_m(t)=\frac{R_s}{r_m}\,
s(t-\frac{r_m-R_s}{c})+n_m(t),
\qquad
r_m=\|\mathbf{p}_s-\mathbf{p}_m\|,
$$

where $s(t)$ is the desired waveform and $n_m(t)$ contains $K$ directional
noise sources, a diffuse field (a sum of random-direction plane waves) and
independent sensor noise.  The beamformer uses the nominal positions.

### Frames and covariance

Mean removal and a symmetric Hamming window:

$$
\tilde{x}_m[n]=(x_m[n]-\bar{x}_m)w_H[n],
\qquad
w_H[n]=\frac{25}{46}-\frac{21}{46}\cos(\frac{2\pi n}{N-1}).
$$

$$
X_m[k]=\sum_{n=0}^{N-1}\tilde{x}_m[n]e^{-j2\pi nk/N},
\qquad k=0,\ldots,N/2,
\qquad
\mathbf{x}[k]=[X_1[k],\ldots,X_M[k]]^T.
$$

$$
\mathbf{R}[k]:=(1-\alpha)\mathbf{R}[k]+\alpha\mathbf{x}[k]\mathbf{x}[k]^H,
\qquad
\alpha=\frac{2}{W+1},
$$

$$
\hat{\mathbf{R}}[k]=
\begin{cases}
\mathbf{R}[k], & k\le 1 \text{ or } k=N/2,\\
0.1\,\mathbf{R}[k-1]+0.8\,\mathbf{R}[k]+0.1\,\mathbf{R}[k+1], & \text{otherwise}.
\end{cases}
$$

With $f_k=k f_s/N$, $\Delta f=f_s/N$ and $N_t$ transition bins (40 by default),

$$
\mathcal{B}=\{k:\ f_{\mathrm{lo}}-N_t\Delta f\le f_k\le f_{\mathrm{hi}}+N_t\Delta f\}.
$$

### Weights

$$
\mathbf{w}_{\mathrm{CBF}}=\frac{\mathbf{a}}{M},
\qquad
\mathbf{w}_{\mathrm{MVDR}}=
\frac{(\mathbf{R}+\delta\mathbf{I})^{-1}\mathbf{a}}
     {\mathbf{a}^H(\mathbf{R}+\delta\mathbf{I})^{-1}\mathbf{a}},
\qquad
\delta=\max(0,\frac{\lambda_{\max}}{10^3}-\lambda_{\min}),
$$

where $\lambda_{\max}$ and $\lambda_{\min}$ are the largest and smallest
eigenvalues of $\mathbf{R}$.

For DCRCB, with steering-error radius $\varepsilon$ (2 mm by default),

$$
e_0=4M\sin^2(\frac{\pi f\varepsilon}{c}),
\qquad
d=M-\frac{e_0}{2},
\qquad
\rho=\frac{M}{d^2}.
$$

Let $\mathbf{R}=\mathbf{U}\boldsymbol{\Gamma}\mathbf{U}^H$,
$\boldsymbol{\Gamma}=\mathrm{diag}(\gamma_1,\ldots,\gamma_M)$ and
$z_m=[\mathbf{U}^H\mathbf{a}]_m$.  The loading $\lambda$ solves

$$
\frac{\displaystyle\sum_{m=1}^{M}
\frac{|z_m|^2}{(\gamma_m^{-1}+\lambda)^2}}
{\displaystyle(\sum_{m=1}^{M}
\frac{|z_m|^2}{\gamma_m^{-1}+\lambda})^2}
=\rho,
$$

on

$$
-\frac{1}{\gamma_{\max}}<\lambda<
\frac{\gamma_{\min}^{-1}
      -\sqrt{M\rho}\,\gamma_{\max}^{-1}}
     {\sqrt{M\rho}-1}.
$$

The robust steering vector and weight are

$$
\hat{\mathbf{a}}=
\frac{d\,(\mathbf{R}^{-1}+\lambda\mathbf{I})^{-1}\mathbf{a}}
     {\mathbf{a}^H(\mathbf{R}^{-1}+\lambda\mathbf{I})^{-1}\mathbf{a}},
\qquad
\mathbf{w}_{\mathrm{DCRCB}}=
\frac{\mathbf{R}^{-1}\hat{\mathbf{a}}}
     {\hat{\mathbf{a}}^H\mathbf{R}^{-1}\hat{\mathbf{a}}}.
$$

If the DCRCB equation has no root, MVDR with diagonal loading is used;
`--dcrcb-fallback cbf` switches that fallback to CBF.  If the MVDR solve also
fails, CBF is used.  Before FIR synthesis the complex weights are averaged over $N_w$ adjacent bins
inside $\mathcal{B}$:

$$
\tilde{w}_m[k]=\frac{1}{N_w}\sum_{j=-(N_w-1)/2}^{(N_w-1)/2}w_m[k+j].
$$

$N_w=0$ selects the nominal FIR resolution, $N_w=N/L$ bins (32 bins for
$L=256$ at $N=8192$); $N_w=1$ disables the smoothing.

### Pre-delay

$$
d_m=
\max_j\mathrm{round}(
\frac{\tau_j}{T_s}+\frac{L-1}{2})
-\mathrm{round}(
\frac{\tau_m}{T_s}+\frac{L-1}{2}),
$$

where $\mathrm{round}(\cdot)$ rounds half away from zero.

### FIR synthesis and hardware output

$$
H_d(m,k)=\overline{w_m[k]}\,e^{+j2\pi f_k d_m/f_s}.
$$

With $\Delta=N_t\Delta f$, the bandpass mask is

$$
G(f)=
\begin{cases}
0, & f<f_{\mathrm{lo}}-\Delta,\\
\dfrac{1}{2}(1-\cos\dfrac{\pi(f-f_{\mathrm{lo}}+\Delta)}{\Delta}),
  & f_{\mathrm{lo}}-\Delta\le f<f_{\mathrm{lo}},\\
1, & f_{\mathrm{lo}}\le f\le f_{\mathrm{hi}},\\
\dfrac{1}{2}(1+\cos\dfrac{\pi(f-f_{\mathrm{hi}})}{\Delta}),
  & f_{\mathrm{hi}}<f\le f_{\mathrm{hi}}+\Delta,\\
0, & f>f_{\mathrm{hi}}+\Delta.
\end{cases}
$$

The masked spectrum is completed Hermitian and transformed:

$$
h_m[n]=\frac{1}{N}\sum_{k=0}^{N-1}H_d(m,k)G(f_k)e^{+j2\pi nk/N}.
$$

The centre $L$ taps are kept, Hann-windowed and mean-removed:

$$
c_m[\ell]=
h_m^{\mathrm{per}}[\ell-\frac{L}{2}]w_{\mathrm{Hann}}[\ell]
-\mu_m,
$$

$$
w_{\mathrm{Hann}}[\ell]=\frac{1}{2}(1-\cos\frac{2\pi\ell}{L-1}),
\qquad
\mu_m=\frac{1}{L}\sum_{\ell=0}^{L-1}
h_m^{\mathrm{per}}[\ell-\frac{L}{2}]w_{\mathrm{Hann}}[\ell].
$$

The causal FPGA FIR bank output is

$$
y[n]=\sum_{m=1}^{M}\sum_{\ell=0}^{L-1}
c_m[\ell]\,x_m[n-d_m-\ell].
$$

The Q31 coefficient scaling and Q16.16 output scale cancel, so this
floating-point convolution is the hardware output up to quantisation.

### System response

$$
C_m(f)=\sum_{\ell=0}^{L-1}c_m[\ell]e^{-j2\pi f\ell/f_s},
\qquad
H_{\mathrm{sys}}(f)=
\sum_{m=1}^{M}C_m(f)\,
e^{-j2\pi f d_m/f_s}\,
e^{-j2\pi f\tau_m}.
$$

### Scan

The default scan is the Capon (MVDR) spatial spectrum:

$$
P_{\mathrm{Capon}}(\theta,\phi)=
\sum_{k\in\{f_{\mathrm{lo}}\le f_k\le f_{\mathrm{hi}}\}}
\frac{1}{
\mathbf{a}^H(f_k;\theta,\phi)\,(\hat{\mathbf{R}}[k]+\delta[k]\mathbf{I})^{-1}\,
\mathbf{a}(f_k;\theta,\phi)}.
$$

`--scan-method cbf` selects the server's conventional scan:

$$
P_{\mathrm{CBF}}(\theta,\phi)=
\frac{1}{M^2}\sum_{k\in\{f_{\mathrm{lo}}\le f_k\le f_{\mathrm{hi}}\}}
\mathbf{a}^H(f_k;\theta,\phi)\,\hat{\mathbf{R}}[k]\,
\mathbf{a}(f_k;\theta,\phi).
$$

The Capon inverse uses the same per-bin diagonal loading $\delta$, and a bin
whose loaded inverse or denominator is invalid falls back to the CBF power for
that bin.  Both scan methods use the same steering delay as the beamformer.
The figure projects the hemisphere orthographically onto $xoy$, $r=\cos\theta$,
$x=r\sin\phi$, $y=r\cos\phi$, and displays linear power normalised to its
maximum.

## CLI

```
python main.py [--task {1,2,3,all}] [--algorithm {cbf,mvdr,dcrcb}]
               [--fir-length L] [--frames N] [--seed SEED]
               [--source-alt DEG] [--source-az DEG]
               [--interferer-alt DEG] [--interferer-az DEG]
               [--interferer-count N] [--diffuse-noise-rms RMS]
               [--diffuse-wave-count N]
               [--ideal-positions] [--dcrcb-radius-mm MM]
               [--dcrcb-fallback {mvdr,cbf}] [--weight-smoothing N]
               [--bandpass-transition-bins N]
               [--scan-method {capon,cbf}] [--outdir DIR]
```

Defaults: DCRCB, $L$ from `fir_config.json` (256), 48 frames, random source
direction, 3 directional noise sources (at least 30 deg apart), an 8-wave
diffuse field, 2 mm position/steering errors, MVDR fallback (CBF if MVDR
fails), automatic $N/L$ weight smoothing, 40-bin bandpass transition and Capon
scan.

## Result figures

<div align="center">
  <img src="./figures/task1_fir_response.png" alt="FIR response and design error" style="width:100%; max-width:760px; height:auto;" />
  <br/>
  <em>Task 1 - expected vs designed FIR bank response, phase and complex error.</em>
</div>

<div align="center">
  <img src="./figures/task2_system_response.png" alt="System response and output comparison" style="width:100%; max-width:760px; height:auto;" />
  <br/>
  <em>Task 2 - overall system response, noise PSD, time-domain output and SNR (single microphone, CBF, configured beamformer).</em>
</div>

<div align="center">
  <img src="./figures/task3_scan_heatmap.png" alt="Spatial scan heat map" style="width:100%; max-width:620px; height:auto;" />
  <br/>
  <em>Task 3 - Capon spatial scan on the xoy plane, linear power.</em>
</div>

`main.py` writes these files to `figures/` and prints the error/SNR summary.

## Requirements

`numpy`, `scipy`, `matplotlib` (see `requirements.txt`).
