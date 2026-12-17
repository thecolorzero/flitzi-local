/* Test-Ersatz für die Blackmagic-API: 3 Eingänge.
   0 = Kamera mit 1080i50 (wandernde Farbbalken + Sinuston), 1 = kein Signal, 2 = belegt. */
const bm = s => Buffer.from(s.substring(0, 4)).readUInt32BE(0);
const HI50 = bm('Hi50');
module.exports = {
  deckLinkVersion: () => 'Mock 14.0',
  getDeviceInfo: () => [0, 1, 2].map(i => ({ modelName: 'DeckLink Quad 2', displayName: 'DeckLink Quad 2 (' + (i + 1) + ')', videoInputConnections: ['SDI'] })),
  capture: async o => {
    if (o.deviceIndex === 2) throw new Error('Device busy');
    const W = 1920, H = 1080, row = W * 2, ok = o.deviceIndex === 0 && (o.displayMode === HI50 || !!o.formatDetection); let n = 0, stopped = false;
    const buf = Buffer.alloc(row * H);
    const bars = [[235, 128, 128], [210, 16, 146], [170, 166, 16], [145, 54, 34], [106, 202, 222], [81, 90, 240], [41, 240, 110], [16, 128, 128]];
    return { type: 'capture', displayModeName: ok ? '1080i50' : '?', width: W, height: H, formatDetection: !!o.formatDetection,
      stop() { stopped = true; },
      frame: () => new Promise(res => setTimeout(() => {
        if (stopped) return; n++;
        if (ok) { const off = (n * 8) % W; for (let y = 0; y < H; y++) for (let x = 0; x < W; x += 2) { const b = bars[Math.floor(((x + off) % W) / (W / 8))]; const p = y * row + x * 2; buf[p] = b[1]; buf[p + 1] = b[0]; buf[p + 2] = b[2]; buf[p + 3] = b[0]; } }
        const sf = 1920, C = o.channels || 2, k = C > 2 ? 2 : 0, a = Buffer.alloc(sf * C * 2); for (let i = 0; i < sf; i++) { const v = Math.round(Math.sin((n * sf + i) * 2 * Math.PI * 440 / 48000) * 8000); a.writeInt16LE(v, (i * C + k) * 2); a.writeInt16LE(v, (i * C + k + 1) * 2); } /* bei mehr als 2 Kanälen liegt der Ton auf 3/4 */
        res({ type: 'frame', video: { type: 'videoFrame', width: W, height: H, rowBytes: row, data: buf, hasNoInputSource: !ok, displayMode: ok ? HI50 : o.displayMode, fps: 25 }, audio: { type: 'audioPacket', sampleFrameCount: sf, data: a } });
      }, 40))
    };
  }
};
