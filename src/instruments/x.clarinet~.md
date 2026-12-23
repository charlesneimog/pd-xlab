# How x.clarinet~ makes sound

Send `57 100` to `[x.clarinet~]`. You have asked for A3 and a particular blowing pressure. Where does the vibration at 220 Hz come from?

The player supplies steady pressure. Air passes through a narrow opening under the reed. The bore responds to this flow with a pressure wave. That pressure changes the force on the reed, which changes the opening and the next flow. If the returning pressure helps the reed supply enough energy to overcome losses, a small disturbance grows into a sustained note. At other pressures the same fingering may give a transient, a different register or silence.

```text
      mouth pressure
             |
             v
     pressure difference <----------------------+
             |                                  |
             v                                  |
    reed opening and speed                      |
             |                                  |
             v                                  |
          air flow --> bore resonances --> mouthpiece pressure
                                                |
                                          DC filter, gain
                                                |
                                             Pd outlet
```

The outlet represents pressure **inside the mouthpiece**. There is no bell radiation model, room or microphone. The pressure sent back to the reed is taken before the output filter and gain.

## Listen to the feedback

Open the [Pd help patch](./x.clarinet~-help.pd) and double-click `[pd listen]` for ready-made controls. Start at low monitor volume and enable DSP.

To build a separate test patch, connect `[x.clarinet~]` through `[*~ 0.1]` to both inputs of `[dac~]`. Connect each message box below to the clarinet's inlet. Send `57 100` to begin and `57 0` to release. For a controlled comparison, start each trial with a fresh object and change one setting before playing.

| Compare | What to listen for |
| --- | --- |
| `modes 1` and `modes 16` | The first setting keeps only the first bore resonance. Listen for the upper partials that return with more modes. The nonlinear reed can still produce harmonics with one mode. |
| `attack 12` and `attack 150` | Slower pressure buildup changes when oscillation begins. Compare this with fading in a recorded note. |
| `reedmotion 0` and `reedmotion 0.2` | Zero removes the flow caused by the moving reed surface. The opening still moves and controls the jet. |
| `reedmodes 1` and `reedmodes 2` | The second bending mode has a small weight and a high frequency. A subtle difference is expected at this pitch. |
| `freq 220` followed by `pressure 1000`, `pressure 3000`, `pressure 4900` and `pressure 0` | Wait between messages. Listen for the transition from a short response to sustained vibration. The exact onset depends on the state left by earlier messages. |

### A measured example

Each trial started with a fresh instance at 48 kHz and the message `57 100`. Each render lasted one second. The table gives the level of each partial relative to the fundamental in that same recording. The analysis used a Hann window on the last half second, then selected the largest FFT magnitude within 10 Hz of each nominal partial.

| Setting | Near 440 Hz | Near 660 Hz | Near 1100 Hz |
| --- | ---: | ---: | ---: |
| Defaults | −60.5 dB | −12.5 dB | −20.9 dB |
| `modes 1` | −33.7 dB | −38.6 dB | −59.3 dB |
| `reedmotion 0` | −61.5 dB | −13.7 dB | −21.4 dB |
| `reedmodes 1` | −60.5 dB | −12.5 dB | −21.0 dB |

The third harmonic changed by about **26 dB** with one bore mode instead of sixteen. Removing the second reed mode changed it by less than 0.1 dB. For this note, the bore experiment gives the clearest demonstration of what the modes do.

## Reading the equations alongside the code

In the [source repository](https://github.com/charlesneimog/pd-xlab/tree/main/src/instruments), open `x.clarinet~.c` and look for `clarinet_tilde_tick`. It advances the entire instrument by one sample. The functions named `clarinet_tilde_update_*` calculate coefficients when a control or the sample rate changes.

A close published match is [Karkar, Vergez and Cochelin (2012), section 2, equations 1–7](https://arxiv.org/pdf/1202.2562#page=2) ([journal article](https://doi.org/10.1121/1.3651231)). That paper studies oscillation thresholds. It provides a way to check the physical equations. The earlier source did not identify which papers its author used. The multimode reed, parameter presets, contact rule and numerical solver below are specific to this implementation.

| Symbol | Meaning | Code | Unit |
| --- | --- | --- | --- |
| $P_m$ | Smoothed mouth pressure | `mouth_pressure` | Pa |
| $p$ | Acoustic pressure at the bore entrance | `pressure` | Pa |
| $d=P_m-p$ | Pressure drop across the reed | `dp` | Pa |
| $h_0,h$ | Rest and instantaneous opening | `opening`, `actual_opening` | m |
| $v$ | Reed tip speed, positive when opening | `tip_velocity` | m/s |
| $U$ | Volume flow into the bore | `flow` | m³/s |
| $T=1/f_s$ | Duration of one sample | `inv_sample_rate` | s |

### 1. The player sets a target pressure

Read `clarinet_tilde_list` and `clarinet_tilde_update_envelope`. For MIDI note $m$ and positive velocity $u$ in the range 0–127,

$$
f_0=440\,2^{(m-69)/12},\qquad P_* = P_{\max}(u/127)^{1.2}.
$$

`57 100` gives $f_0=220$ Hz and $P_*\approx4879$ Pa with `maxpressure 6500`. The exponent 1.2 is a performance choice. A zero velocity sets the target to zero without retuning. `breath 0.5` sets half of `maxpressure`, while `pressure 3250` sets 3250 Pa directly.

The pressure follows a first-order response. With $\tau$ equal to `attack` or `release` converted from milliseconds to seconds,

$$
a=e^{-T/\tau},\qquad P_m[k+1]=aP_m[k]+(1-a)P_*.
$$

After one time constant the pressure has moved about 63% of the way to the target. At 48 kHz, with the default 12 ms attack, the first sample reaches just 8.46 Pa. The time taken for the tone to speak also depends on how fast the feedback grows.

### 2. The bore stores pressure in resonances

A **mode** is a vibration pattern that rings at a particular frequency and decays at a particular rate. In a cylindrical pipe with the reed end approximately closed and the other end open, the shortest standing wave that fits has a quarter wavelength in the pipe. The next fits three quarters, then five quarters. This gives the familiar 1, 3, 5 sequence. [This UNSW article compares ideal pipes with real clarinet impedance and sound spectra](https://www.phys.unsw.edu.au/~jw/reprints/AAclarinet.pdf#page=3).

Read `clarinet_tilde_update_bore`. For a zero-based mode index $i$, the default model uses

$$
f_i=f_0(2i+1)(1+i\,\mathrm{stretch}),\qquad
Q_i=\max\left(2,\frac{\mathrm{boreq}}{1+i\,\mathrm{qloss}}\right).
$$

Here $f_0$ is the requested fundamental. Larger $Q$ means slower decay. The stretch and loss laws are adjustable approximations. With `freq 220` and default stretch, the first three peaks are centered near 220, 660.79 and 1102.64 Hz. The oscillation frequency can shift when the reed interacts with them.

**Impedance** describes the pressure a given flow produces at a frequency. Equations 2–4 of [Karkar et al.](https://arxiv.org/pdf/1202.2562#page=3) express it as a sum of complex modes. Each stores two real numbers, enough to track both strength and phase. In the code's notation,

$$
s_i=-\pi f_i/Q_i+j2\pi f_i,\quad
Z_c=\frac{\rho c}{\pi r^2},\quad
R_i=4f_0 Z_c(C_{\mathrm{re},i}+jC_{\mathrm{im},i}).
$$

Here $j^2=-1$, $r$ is `boreradius`, $\rho$ is air density and $c$ is sound speed. The real part of the pole $s_i$ determines decay and the imaginary part determines rotation. The complex **residue** $R_i$ sets how strongly and at what phase the flow drives the mode. The default normalized pair is $(1,0)$. The scale $4f_0=c/L$ follows from the ideal quarter-wave length $L=c/(4f_0)$. `temperature` changes $c$ and $\rho$ in `clarinet_tilde_update_air`. The pitch stays tied to the requested frequency.

Each complex pressure $z_i$ obeys

$$
\dot z_i=s_i z_i+R_i U,\qquad p=2\sum_i\operatorname{Re}(z_i).
$$

The factor two includes the conjugate half of each pole pair. Hold $U$ constant for one sample and integrate. The contribution of the previous state is $e^{s_iT}z_i$. The contribution from flow is the integral of $R_i e^{s_i t}U$ from 0 to $T$. Thus

$$
z_i[k+1]=a_i z_i[k]+b_i U,\qquad
a_i=e^{s_iT},\qquad b_i=R_i\frac{e^{s_iT}-1}{s_i}.
$$

This is [zero-order hold discretization, University of Washington ME 547](https://faculty.washington.edu/chx/teaching/me547/10-Discretization%20of%20State-Space%20System%20Models%20%28ME547--Linear-Systems-handout-light%29.pdf#page=9). It is exact for this linear equation under the held-input assumption. The coupled nonlinear instrument still requires an approximation.

Collecting the old state and the new flow separately gives the key shortcut used in the solver.

$$
p=p_{\mathrm{free}}+KU,\qquad
p_{\mathrm{free}}=2\sum_i\operatorname{Re}(a_i z_i[k]),\qquad
K=2\sum_i\operatorname{Re}(b_i).
$$

`p_free` is what the bore would do during this sample with zero input. `bore_feedthrough` is $K$. The solver can now try many possible flows without advancing the entire bore each time.

### 3. Pressure bends the reed

Read `clarinet_tilde_update_reed`. In [Karkar et al., equation 1](https://arxiv.org/pdf/1202.2562#page=2), pressure drives a damped spring with inertia. This code extends that idea to several bending modes. Each contributes a displacement $x_i$ and velocity $v_i=\dot x_i$ to the tip.

$$
h=h_0+\sum_i x_i,\qquad v=\sum_i v_i,
$$

$$
\ddot x_i+\frac{\omega_i}{Q_i}\dot x_i+\omega_i^2 x_i
=\omega_i^2 g_i d,\qquad
g_i=-\frac{h_0}{P_{\mathrm{close}}}\frac{w_i}{\sum_{\mathrm{active}} w_i}.
$$

The $w_i$ are signed compliance weights. In static equilibrium, velocity and acceleration vanish. Then $x_i=g_i d$, so the sum gives $h=h_0(1-d/P_{\mathrm{close}})$ whenever at least one mode is active. With `opening 0.0004` and `closepressure 7000`, a steady pressure difference of 3500 Pa leaves a 0.2 mm gap. This is why the code normalizes the active weights.

#### Where the reed numbers come from

A uniform beam clamped at one end and free at the other is a useful first approximation to a reed. The [cantilever derivation in section 3.1 of this DTU thesis](https://backend.orbit.dtu.dk/ws/portalfiles/portal/5253955/Peter.pdf#page=28) gives the root equation $\cos\beta\cosh\beta=-1$. The first roots are approximately 1.8751, 4.6941, 7.8548 and 10.9955. Since bending frequency scales with $\beta^2$, dividing each squared root by the first gives the `ratios` array in `clarinet_tilde_new`.

| Mode | Ratio | Frequency at `reedfreq 2200` | Weight $w_i$ |
| --- | ---: | ---: | ---: |
| 1 | 1 | 2200 Hz | 1.565984 |
| 2 | 6.266893 | 13,787 Hz | −0.022098 |
| 3 | 17.547482 | 38,604 Hz | 0.001653 |
| 4 | 34.386061 | 75,649 Hz | −0.000308 |

The following reconstruction explains the stored weights. For a uniform pressure load, a mode's contribution to tip motion is proportional to its tip value times the integral of its shape, divided by its modal mass and squared frequency. For the standard unit-length cantilever shape, define $r_i=(\beta_i/\beta_1)^2$ and number modes from **one** in this formula.

$$
\sigma_i=\frac{\cosh\beta_i+\cos\beta_i}{\sinh\beta_i+\sin\beta_i},
\qquad
w_i=\frac{4(-1)^{i-1}\sigma_i}{\beta_i r_i^2}.
$$

The factor four comes from the tip value $\pm2$ and the shape integral $2\sigma_i/\beta_i$ with unit modal mass. The formula reproduces the table to the digits shown. For higher modes the implementation approximates $\beta_i$ by $(i-1/2)\pi$ and $\sigma_i$ by 1. A real tapered reed held by a lip can have different modes. At 48 kHz the code excludes reed frequencies at or above 21.6 kHz, so requesting four modes at the default reed frequency still uses only two.

#### From the oscillator to four coefficients

The code sets $\omega_i=2\pi f_{\mathrm{reed}}r_i$ and reduces reed Q with zero-based index $i$ according to $\max(0.55,\mathrm{reedq}/(1+0.12i))$. For a single mode, suppress the index and write the state as $y=(x,v)^T$. With $d$ held constant, its equilibrium is $y_*=(gd,0)^T$. Subtracting that equilibrium leaves a freely decaying oscillator.

$$
A=\begin{pmatrix}0&1\\-\omega^2&-\omega/Q\end{pmatrix},
\qquad M=e^{AT},\qquad
y[k+1]=M y[k]+(I-M)y_*.
$$

For $\lambda=\omega/(2Q)$, $\omega_d=\sqrt{\omega^2-\lambda^2}$, $C=\cos(\omega_dT)$ and $S=\sin(\omega_dT)/\omega_d$,

$$
M=e^{-\lambda T}
\begin{pmatrix}
C+\lambda S&S\\
-\omega^2 S&C-\lambda S
\end{pmatrix}.
$$

These are `p11` through `p22`. Expanding $(I-M)y_*$ gives `x_gain` $=(1-M_{11})g$ and `v_gain` $=-M_{21}g$. Summing across modes gives the opening and velocity for **any trial pressure** without committing the state.

$$
h(d)=h_{\mathrm{free}}+G_h d,\qquad v(d)=v_{\mathrm{free}}+G_v d.
$$

### 4. Air crosses the opening

Read `clarinet_tilde_deterministic_flow`. Bernoulli's pressure-to-speed relation gives a speed of $\sqrt{2|d|/\rho}$. Multiplying by the channel area gives volume per second. Equation 5 of [Karkar et al.](https://arxiv.org/pdf/1202.2562#page=3) gives this jet law. The code adds a discharge coefficient $C_d$ and closes the jet when the gap reaches zero.

$$
U_{\mathrm{jet}}(d)=C_d W\max(0,h(d))\operatorname{sgn}(d)
\sqrt{2|d|/\rho}.
$$

`discharge` sets $C_d$ and `reedwidth` sets $W$. The sign allows reverse flow. For experimental measurements of how the opening and flow change with pressure, see [Dalmont, Gilbert and Ollivier (2003)](https://doi.org/10.1121/1.1603235).

An intuitive consequence follows by inserting the static gap into the jet equation. For $0<d<P_{\mathrm{close}}$, flow is proportional to $(1-d/P_{\mathrm{close}})\sqrt d$. Differentiating gives a maximum at $d=P_{\mathrm{close}}/3$. Beyond that, blowing harder closes the gap enough to **reduce** the flow. This simple maximum alone cannot predict the dynamic playing threshold.

**A sign difference worth testing.** The moving reed surface also displaces air. With positive velocity opening the gap, [Karkar et al., equations 6–7](https://arxiv.org/pdf/1202.2562#page=3) subtract $S_r v$. The restored code uses

$$
U(d)=U_{\mathrm{jet}}(d)+\mathrm{reedmotion}\,S_r v(d).
$$

Here $S_r$ is `reedarea`. Both descriptions use an opening-positive coordinate. The sign difference changes the feedback and remains an unresolved physical modeling question. The original plus sign preserves the existing sound. `reedmotion 0` isolates the jet. The current control range cannot reverse the sign.

### 5. Solve the feedback loop for one sample

The reed needs the bore pressure to determine flow, while the bore needs that flow to determine pressure. Substituting $p=p_{\mathrm{free}}+KU(d)$ into $d=P_m-p$ leaves one scalar unknown.

$$
F(d)=d+K U(d)-(P_m-p_{\mathrm{free}})=0.
$$

`clarinet_tilde_tick` starts with the previous pressure drop. It estimates the slope by trying a slightly larger and smaller pressure, then takes a Newton step.

$$
F'(d)\approx 1+K\frac{U(d+\epsilon)-U(d-\epsilon)}{2\epsilon},
\qquad d_{\mathrm{next}}=d-\frac{F(d)}{F'(d)}.
$$

The implementation uses $\epsilon=0.1+10^{-4}|d|$ in Pa, at most eight steps and a residual tolerance of $10^{-5}$ Pa. It limits each step to 4000 Pa, the drop to ±20000 Pa and the flow to ±0.003 m³/s. The last estimate is used even if convergence fails. These limits bound computational work and extreme values. They do not establish stability for every setting.

**Trace the first sample.** At 48 kHz, starting from silence with `57 100`, $p_{\mathrm{free}}=0$, $P_m\approx8.46349$ Pa and $K\approx1.30275\times10^6$ Pa·s/m³. The solve gives $d\approx1.45974$ Pa. The predicted pressure is therefore about 7.00375 Pa. With the default noise added after the solve, the committed pressure is about 6.98112 Pa. The first outlet sample is approximately 0.000837734. The difference between predicted and committed pressure illustrates where the noise enters.

### 6. Commit the state and produce audio

1. Update each reed mode at the last trial pressure. If the gap would be negative, correct the first mode so the tip lands on the mouthpiece. Reflect closing velocity using `contact`. The flow for this sample still uses the pre-correction prediction. This contact rule is a local approximation.
2. Add $0.08\,\mathrm{noise}\,|U|\xi$ with a pseudorandom $\xi$ between −1 and 1, then clamp the combined flow again. Keeping noise outside the iterations gives the same flow for repeated trials at the same pressure.
3. Update each $z_i$ and sum the real parts to obtain $p$. Nonfinite or excessive modal states trigger a reset. A sustained pressure target can excite the model again.
4. Remove the steady component with $y[k]=p[k]-p[k-1]+e^{-2\pi\,15T}y[k-1]$. Multiply by `gain`, initially 0.00012. The outlet has no peak limiter.

## Try a custom bore

`[x.clarinet~ 220 16 64 8]` sets the initial frequency, requested bore count, bore capacity and reed capacity, in that order. The defaults are 146.832 Hz, 16, 32 and 4. The reed starts with up to two modes. Allocation happens at creation and the two arrays share a 1 MiB guard against excessive requests. The sample loop skips bore frequencies at or below 5 Hz or at or above $0.47f_s$ and reed frequencies at or above $0.45f_s$.

Send `mode 2 3 35 1 0`. This gives the second bore resonance exactly three times the fundamental, a Q of 35 and a normalized residue of $1+j0$. Changing `freq` retunes it. Changing `stretch`, `qloss` or `boreq` affects only the other, automatic modes. Recreate the object to discard custom overrides.

[fit_clarinet_impedance.py](https://github.com/charlesneimog/pd-xlab/blob/main/src/instruments/fit_clarinet_impedance.py) estimates poles and residues from measured complex impedance. Its `build_exact_modal_matrix` represents the same conjugate pairs as section 2. The script fits the normalized impedance $Z/Z_c$, then divides the fitted residues by $4f_0$ for the `mode` message. Its text export contains a `resetmodes` line that this version of the Pd external does not register. Start with a fresh object and skip that line and the comment lines. A fit describes the measured fingering. Simply transposing it cannot capture every change of tone-hole configuration.
