// MPU6050 board orientation estimated from the direction of acceleration.
class ImuTilt extends HTMLElement {
  connectedCallback() {
    this.innerHTML = `
      <style>
        imu-tilt {display:block; min-width:0}
        imu-tilt .plothead {gap:4px 10px; flex-wrap:wrap}
        imu-tilt .stage {position:relative; margin:6px 0; border-radius:8px; background:#f3f8fa}
        imu-tilt canvas {width:100%; height:178px}
        imu-tilt .waiting {position:absolute; inset:0; display:grid; place-items:center; color:#65798c; font-size:14px}
        imu-tilt .waiting[hidden] {display:none}
        imu-tilt .readings {font-size:13px; color:#435a6e; font-variant-numeric:tabular-nums}
      </style>
      <section class="plot" aria-label="MPU6050 三軸傾斜圖">
        <div class="plothead"><span class="legend">MPU6050 傾斜姿態</span><span class="controlslabel" data-angles></span></div>
        <div class="stage"><canvas aria-label="感測板與 X、Y、Z 軸的立體示意"></canvas><span class="waiting">等待三軸加速度資料</span></div>
        <div class="readings" data-raw></div><div class="detail">依重力方向估算傾角，快速晃動時角度會受加速度影響。</div>
      </section>`;
    this.canvas = this.querySelector('canvas');
    this.observer = new ResizeObserver(() => this.draw());
    this.observer.observe(this.canvas);
    this.update(null);
  }

  disconnectedCallback() {
    this.observer.disconnect();
    cancelAnimationFrame(this.frame);
    this.frame = null;
  }

  static angles(sample) {
    if (!sample) return null;
    const {ax, ay, az} = sample;
    if (![ax, ay, az].every(Number.isFinite) || Math.hypot(ax, ay, az) === 0) return null;
    return {roll: Math.atan2(ay, az), pitch: Math.atan2(-ax, Math.hypot(ay, az))};
  }

  update(state) {
    const sample = state?.connected ? state.acceleration : null;
    this.target = ImuTilt.angles(sample);
    this.querySelector('[data-raw]').textContent = sample
      ? `原始讀值　X ${sample.ax}　Y ${sample.ay}　Z ${sample.az}` : '原始讀值　X —　Y —　Z —';
    const waiting = this.querySelector('.waiting');
    waiting.hidden = Boolean(this.target);
    if (!this.target) {
      cancelAnimationFrame(this.frame);
      this.frame = null;
      this.pose = null;
      waiting.textContent = sample ? '加速度方向無法判定' : '等待三軸加速度資料';
      this.querySelector('[data-angles]').textContent = '';
      this.draw();
      return;
    }
    const degrees = angle => `${Math.round(angle * 180 / Math.PI)}°`;
    this.querySelector('[data-angles]').textContent = `側傾 ${degrees(this.target.roll)}　俯仰 ${degrees(this.target.pitch)}`;
    if (!this.pose) this.pose = {...this.target};
    if (this.frame == null) {
      this.previousTime = performance.now();
      this.frame = requestAnimationFrame(time => this.animate(time));
    }
  }

  animate(time) {
    // Time-based smoothing avoids extra rotation when polls repeat a reading.
    const weight = 1 - Math.exp(-Math.max(0, time - this.previousTime) / 70);
    this.previousTime = time;
    const delta = this.target.roll - this.pose.roll;
    const rollStep = Math.atan2(Math.sin(delta), Math.cos(delta));
    const pitchStep = this.target.pitch - this.pose.pitch;
    this.frame = null;
    if (Math.max(Math.abs(rollStep), Math.abs(pitchStep)) > 0.002) {
      this.pose.roll += rollStep * weight;
      this.pose.pitch += pitchStep * weight;
      this.frame = requestAnimationFrame(next => this.animate(next));
    } else {
      this.pose = {...this.target};
    }
    this.draw();
  }

  draw() {
    const {width, height} = this.canvas.getBoundingClientRect();
    if (!width || !height) return;
    const dpr = window.devicePixelRatio || 1;
    if (this.canvas.width !== Math.round(width * dpr) || this.canvas.height !== Math.round(height * dpr)) {
      this.canvas.width = Math.round(width * dpr);
      this.canvas.height = Math.round(height * dpr);
    }
    const ctx = this.canvas.getContext('2d');
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, width, height);
    if (!this.pose) return;
    const scale = Math.min(width / 240, height / 175);
    ctx.translate(width / 2, height / 2 + 5);
    ctx.scale(scale, scale);

    // An oblique view exposes the top and front edges of a level board.
    const project = ([x, y, z]) => [.94*x + .34*y, .18*x - .50*y - .85*z, .29*x - .80*y + .53*z];
    const cr = Math.cos(this.pose.roll), sr = Math.sin(this.pose.roll);
    const cp = Math.cos(this.pose.pitch), sp = Math.sin(this.pose.pitch);
    const board = ([x, y, z]) => {
      const raised = sr*y + cr*z;
      return project([cp*x + sp*raised, cr*y - sr*z, -sp*x + cp*raised]);
    };
    const shape = (points, color, fill = false) => {
      ctx.beginPath();
      ctx.moveTo(points[0][0], points[0][1]);
      for (const [x, y] of points.slice(1)) ctx.lineTo(x, y);
      if (fill) { ctx.closePath(); ctx.fillStyle = color; ctx.fill(); }
      else { ctx.strokeStyle = color; ctx.stroke(); }
    };
    ctx.lineWidth = 0.7;
    for (let i = -60; i <= 60; i += 20) {
      shape([project([i,-70,-42]), project([i,70,-42])], '#dce7ec');
      shape([project([-80,i,-42]), project([80,i,-42])], '#dce7ec');
    }
    const rectangle = (x, y, z) => [[-x,-y,z],[x,-y,z],[x,y,z],[-x,y,z]].map(board);
    const top = rectangle(52, 32, 3), bottom = rectangle(52, 32, -3);
    const faces = [{points:top, color:'#1e7a79'}, {points:bottom, color:'#28545e'}];
    for (let i = 0; i < 4; i++) {
      const j = (i + 1) % 4;
      faces.push({points:[top[i],top[j],bottom[j],bottom[i]], color:i % 2 ? '#24555f' : '#184751'});
    }
    const depth = face => face.points.reduce((sum, p) => sum + p[2], 0);
    for (const face of faces.sort((a, b) => depth(a) - depth(b))) {
      shape(face.points, face.color, true);
      if (face.points === top) {
        shape(rectangle(13, 12, 3.5), '#243c48', true);
        for (const x of [-41, 41]) for (const y of [-22, 22]) {
          const pad = Array.from({length:12}, (_, i) => {
            const angle = i * Math.PI / 6;
            return board([x + 3.5*Math.cos(angle), y + 3.5*Math.sin(angle), 3.5]);
          });
          shape(pad, '#d9c186', true);
        }
      }
    }
    const axes = [['X',[76,0,0],'#ac3546'], ['Y',[0,58,0],'#08785e'], ['Z',[0,0,62],'#345fba']];
    const origin = board([0,0,0]);
    ctx.lineWidth = 2;
    ctx.font = 'bold 13px Segoe UI, sans-serif';
    for (const [label, tip, color] of axes) {
      const point = board(tip);
      shape([origin, point], color);
      ctx.fillStyle = color;
      ctx.beginPath(); ctx.arc(point[0], point[1], 2.5, 0, Math.PI * 2); ctx.fill();
      ctx.fillText(label, point[0] + 4, point[1] - 4);
    }
  }
}

customElements.define('imu-tilt', ImuTilt);
