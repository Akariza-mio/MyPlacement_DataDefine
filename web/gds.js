// MyPlacer writes a flat GDSII TOP cell containing axis-aligned BOUNDARY rectangles.
export function readRectangles(buffer) {
  const data = new DataView(buffer);
  const counts = new Map();
  const bounds = [Infinity, Infinity, -Infinity, -Infinity];
  function scan(visit) {
    let offset = 0, layer = null, rect = null, ended = false;
    while (offset + 4 <= data.byteLength) {
      const length = data.getUint16(offset);
      if (length < 4 || offset + length > data.byteLength) break;
      const type = data.getUint8(offset + 2);
      if (type === 0x08) { layer = null; rect = null; }
      if (type === 0x0d && length === 6) layer = data.getUint16(offset + 4);
      if (type === 0x10 && length === 44) {
        const x1 = data.getInt32(offset + 4), y1 = data.getInt32(offset + 8);
        const x2 = data.getInt32(offset + 20), y2 = data.getInt32(offset + 24);
        rect = [Math.min(x1, x2), Math.min(y1, y2), Math.max(x1, x2), Math.max(y1, y2)];
      }
      if (type === 0x11 && rect && layer !== null) visit(layer, rect);
      if (type === 0x04) ended = true;
      offset += length;
    }
    if (!ended || offset !== data.byteLength) throw new Error("GDS 文件不完整。");
  }

  scan((layer, rect) => {
    counts.set(layer, (counts.get(layer) || 0) + 1);
    for (let i = 0; i < 2; i++) {
      bounds[i] = Math.min(bounds[i], rect[i]);
      bounds[i + 2] = Math.max(bounds[i + 2], rect[i + 2]);
    }
  });
  if (!counts.size || bounds[0] === bounds[2] || bounds[1] === bounds[3])
    throw new Error("GDS 文件中没有可显示的布局范围。");
  const layers = new Map([...counts].map(([layer, count]) => [layer, new Int32Array(count * 4)]));
  counts.clear();
  scan((layer, rect) => {
    const offset = counts.get(layer) || 0;
    layers.get(layer).set(rect, offset);
    counts.set(layer, offset + 4);
  });
  return {layers, bounds};
}

const STYLES = {
  1: ["核心区", "#8ba7ca"], 2: ["布局行", "#355069"],
  10: ["固定对象", "#f99678"], 11: ["可移动单元", "#62c9f5"],
};

export class LayoutView {
  constructor(canvas, layerPanel) {
    this.canvas = canvas;
    this.layerPanel = layerPanel;
    this.ctx = canvas.getContext("2d");
    this.resize = new ResizeObserver(() => this.drawSoon());
    this.resize.observe(canvas);
    canvas.addEventListener("wheel", event => {
      if (!this.data) return;
      event.preventDefault();
      const rect = canvas.getBoundingClientRect();
      const x = event.clientX - rect.left, y = event.clientY - rect.top;
      const scale = Math.min(this.fitScale * 4096, Math.max(this.fitScale / 2,
        this.scale * Math.exp(-event.deltaY * .002)));
      const ratio = scale / this.scale;
      this.tx = x - (x - this.tx) * ratio;
      this.ty = y - (y - this.ty) * ratio;
      this.scale = scale;
      this.drawSoon();
    }, {passive: false});
    canvas.addEventListener("pointerdown", event => {
      if (event.button !== 0 || !this.data) return;
      canvas.setPointerCapture(event.pointerId);
      this.drag = [event.clientX - this.tx, event.clientY - this.ty];
    });
    canvas.addEventListener("pointermove", event => {
      if (!this.drag) return;
      this.tx = event.clientX - this.drag[0];
      this.ty = event.clientY - this.drag[1];
      this.drawSoon();
    });
    canvas.addEventListener("lostpointercapture", () => { this.drag = null; });
  }

  setData(data) {
    this.data = data;
    this.active = new Set(data.layers.keys());
    this.layerPanel.replaceChildren();
    for (const layer of [...this.active].sort((a, b) => a - b)) {
      const [name, color] = STYLES[layer] || [`图层 ${layer}`, "#ddd"];
      const label = document.createElement("label");
      const box = document.createElement("input");
      const swatch = document.createElement("span");
      box.type = "checkbox";
      box.checked = true;
      swatch.className = "swatch";
      swatch.style.backgroundColor = color;
      box.addEventListener("change", () => {
        if (box.checked) this.active.add(layer);
        else this.active.delete(layer);
        this.drawSoon();
      });
      label.append(box, swatch, name);
      this.layerPanel.append(label);
    }
    this.fit();
  }

  fit() {
    if (!this.data || !this.canvas.clientWidth || !this.canvas.clientHeight) return;
    const [x1, y1, x2, y2] = this.data.bounds;
    const w = this.canvas.clientWidth, h = this.canvas.clientHeight;
    this.fitScale = .91 * Math.min(w / (x2 - x1), h / (y2 - y1));
    this.scale = this.fitScale;
    this.tx = w / 2 - (x1 + x2) / 2 * this.scale;
    this.ty = h / 2 + (y1 + y2) / 2 * this.scale;
    this.drawSoon();
  }

  drawSoon() {
    if (this.frame) return;
    this.frame = requestAnimationFrame(() => {
      this.frame = null;
      this.draw();
    });
  }

  draw() {
    const {canvas, ctx, data, scale, tx, ty} = this;
    const w = canvas.clientWidth, h = canvas.clientHeight;
    if (!data || !w || !h || !scale) return;
    const dpr = Math.min(devicePixelRatio || 1, 2);
    if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) {
      canvas.width = Math.round(w * dpr);
      canvas.height = Math.round(h * dpr);
    }
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, w, h);
    for (const layer of [...data.layers.keys()].sort((a, b) => a - b)) {
      if (!this.active.has(layer)) continue;
      const rects = data.layers.get(layer);
      ctx.fillStyle = ctx.strokeStyle = STYLES[layer]?.[1] || "#ddd";
      for (let i = 0; i < rects.length; i += 4) {
        const l = tx + rects[i] * scale, r = tx + rects[i + 2] * scale;
        const t = ty - rects[i + 3] * scale, b = ty - rects[i + 1] * scale;
        if (l > w || r < 0 || t > h || b < 0) continue;
        if (layer <= 2) ctx.strokeRect(l, t, r - l, b - t);
        else ctx.fillRect(l, t, Math.max(.65, r - l), Math.max(.65, b - t));
      }
    }
  }
}
