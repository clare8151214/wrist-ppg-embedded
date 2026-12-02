// Live IR spectrum for the PPG viewer. Each row is [session, sequence, read_us, red, ir].
class IrSpectrum extends HTMLElement {
  connectedCallback() {
    this.innerHTML = `
      <style>
        ir-spectrum { display: block; }
        ir-spectrum .plothead { flex-wrap: wrap; gap: 4px 16px; }
        ir-spectrum .detail { margin: 0 0 4px; }
        ir-spectrum .bandkey { display: inline-block; width: 12px; height: 10px; background: #dceff1; }
      </style>
      <section class="plot">
        <div class="plothead"><span class="legend ir">IR 功率頻譜</span><span class="controlslabel" data-status>等待即時 IR 資料</span></div>
        <p class="detail">功率密度（counts²/Hz） · <span class="bandkey"></span> 脈搏分析頻帶 0.65–3.5 Hz · 扣除平均值、套用 Hann 窗</p>
        <canvas aria-label="IR 功率頻譜，橫軸為頻率 Hz，縱軸為功率密度"></canvas>
      </section>`;
  }

  static compute(points, seconds) {
    // 1. 取最新一段連續的 IR，用裝置時間算這段的實際取樣率。
    const end = points.length - 1;
    if (end < 1) return null;
    const cutoff = points[end][2] - seconds * 1e6;
    let start = end;
    while (start > 0) {
      const current = points[start];
      const previous = points[start - 1];
      if (previous[2] <= cutoff || previous[2] >= current[2] ||
          previous[0] !== current[0] || previous[1] + 1 !== current[1]) break;
      start--;
    }
    const count = end - start + 1;
    const elapsed = (points[end][2] - points[start][2]) / 1e6;
    if (count < 4 || elapsed <= 0) return null;
    const sampleRate = (count - 1) / elapsed;
    if (elapsed + 1.5 / sampleRate < seconds) return null;

    // 2. 扣掉 IR 平均值，再用 Hann 窗讓兩端漸弱，減少切段造成的頻譜洩漏。
    let sum = 0;
    for (let i = start; i <= end; i++) sum += points[i][4];
    const mean = sum / count;
    const windowed = new Float64Array(count);
    let windowEnergy = 0;
    for (let i = 0; i < count; i++) {
      const weight = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / (count - 1));
      windowed[i] = (points[start + i][4] - mean) * weight;
      windowEnergy += weight * weight;
    }

    // 3. Goertzel 逐一計算顯示範圍內的 DFT 頻點，換算成單邊功率密度（counts²/Hz）。
    const binHz = sampleRate / count;
    const maxHz = Math.min(10, sampleRate / 2);
    const lastBin = Math.min(Math.floor(count / 2), Math.floor(maxHz / binHz + 1e-9));
    const power = new Float64Array(lastBin + 1);
    for (let k = 1; k <= lastBin; k++) {
      const angle = 2 * Math.PI * k / count;
      const cosine = Math.cos(angle);
      let older = 0, previous = 0;
      for (let i = 0; i < count; i++) {
        const current = windowed[i] + 2 * cosine * previous - older;
        older = previous;
        previous = current;
      }
      const real = previous - older * cosine;
      const imaginary = older * Math.sin(angle);
      const sides = 2 * k === count ? 1 : 2;
      power[k] = sides * (real * real + imaginary * imaginary) / (sampleRate * windowEnergy);
    }
    return {binHz, maxHz, power};
  }

  update(state, seconds) {
    const live = state?.connected && state.fresh && !state.error &&
      !state.bpm?.reasons?.includes('stream_stopped');
    const spectrum = live ? IrSpectrum.compute(state.points, seconds) : null;
    const status = this.querySelector('[data-status]');
    const canvas = this.querySelector('canvas');
    const rect = canvas.getBoundingClientRect();
    const scale = window.devicePixelRatio || 1;
    canvas.width = Math.round(rect.width * scale);
    canvas.height = Math.round(rect.height * scale);
    const ctx = canvas.getContext('2d');
    ctx.scale(scale, scale);
    ctx.font = '11px Segoe UI';

    if (!spectrum) {
      status.textContent = live ? `等待連續 ${seconds} 秒 IR 資料` : '等待即時 IR 資料';
      ctx.fillStyle = '#71839a';
      ctx.textAlign = 'center';
      ctx.fillText(status.textContent, rect.width / 2, rect.height / 2);
      return;
    }

    const {power, binHz, maxHz} = spectrum;
    let peak = 0;
    for (let k = 1; k < power.length; k++) {
      if (power[k] > power[peak]) peak = k;
    }
    status.textContent = peak ? `最強頻率 ${(peak * binHz).toFixed(2)} Hz` : '所選區段沒有 IR 起伏';
    const ceiling = power[peak] || 1;
    const left = 64, right = rect.width - 24, top = 12, bottom = rect.height - 26;
    const x = hz => left + (right - left) * hz / maxHz;
    const y = value => bottom - (bottom - top) * value / ceiling;

    if (maxHz > 0.65) {
      ctx.fillStyle = '#e7f4f5';
      ctx.fillRect(x(0.65), top, x(Math.min(3.5, maxHz)) - x(0.65), bottom - top);
    }
    ctx.strokeStyle = '#e0e8ef';
    ctx.fillStyle = '#62758d';
    ctx.textAlign = 'right';
    for (let i = 0; i <= 4; i++) {
      const value = ceiling * i / 4;
      const yy = y(value);
      ctx.beginPath();
      ctx.moveTo(left, yy);
      ctx.lineTo(right, yy);
      ctx.stroke();
      ctx.fillText(value.toLocaleString('en-US', {notation: 'compact', maximumSignificantDigits: 2}), left - 7, yy + 4);
    }
    ctx.textAlign = 'center';
    for (let i = 0; i <= 5; i++) {
      const hz = i * maxHz / 5;
      ctx.fillText(Number(hz.toFixed(1)) + ' Hz', x(hz), bottom + 18);
    }
    ctx.strokeStyle = '#087d93';
    ctx.lineWidth = 1.7;
    ctx.beginPath();
    ctx.moveTo(x(0), y(0));
    for (let k = 1; k < power.length; k++) ctx.lineTo(x(k * binHz), y(power[k]));
    ctx.stroke();
  }
}

customElements.define('ir-spectrum', IrSpectrum);
