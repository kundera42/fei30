// Takes the place of the box: the web app talks to this instead of the ESP-01.
// The planes are invented. They fly straight on and come back on the other side.
window.sim = (() => {
  const fw = firmware, mem = () => new Uint8Array(fw.memory.buffer);
  const now = () => performance.now() | 0;
  const RANGE = 24, NM = Math.PI / 180;
  const TYPES = [['KLM', 'KLM', 'B738 E190 B77W E295'], ['TRA', 'TRANSAVIA', 'B738 A21N'], ['EZY', 'EASYJET', 'A320 A20N'],
    ['RYR', 'RYANAIR', 'B738 B38M'], ['DLH', 'LUFTHANSA', 'A20N A321'], ['BAW', 'BRITISH AWYS', 'A320 A319'],
    ['UAE', 'EMIRATES', 'A388 B77W'], ['DAL', 'DELTA', 'A333 B764']];
  const random = (a, b) => a + Math.random() * (b - a);
  const planes = Array.from({length: 26}, (_, i) => {
    const [code, airline, types] = TYPES[i % TYPES.length], list = types.split(' '), low = i % 3 == 0;
    return {call: code + Math.floor(random(100, 1999)), airline, type: list[Math.floor(random(0, list.length))],
      x: random(-RANGE, RANGE), y: random(-RANGE, RANGE), track: Math.floor(random(0, 360)),
      alt: Math.round(low ? random(12, 90) : random(240, 390)) * 100, speed: Math.round(low ? random(150, 260) : random(400, 490))};
  });
  const s = {alive: true, state: 1, fault: 0, uptime: 0, reset: 'power', loader: true, board: true, stm: '2.0', esp: '3.0',
    rssi: -58, heap: 27000, scene: 5, range: 20, sleep: 120, text: 'FERRANTI|FE130', receiver: '192.168.1.10/skyaware'};
  let since = now(), last = 0, list = [], total = 0;

  function send(text) {
    const at = fw.buffer();
    mem().set([...text].map(c => c.charCodeAt(0)).concat(0), at);
    fw.command(now());
  }

  function radar() {
    const t = now(), hours = (t - last) / 3600000;
    last = t;
    for (const p of planes) {
      p.x += Math.sin(p.track * NM) * p.speed * hours;
      p.y += Math.cos(p.track * NM) * p.speed * hours;
      if (Math.hypot(p.x, p.y) > RANGE * 1.4) { p.x *= -.98; p.y *= -.98; }
      p.dist = Math.round(Math.hypot(p.x, p.y) * 10) / 10;
      p.bearing = Math.round(Math.atan2(p.x, p.y) / NM + 360) % 360;
    }
    total = planes.length;
    list = planes.filter(p => p.dist <= s.range).sort((a, b) => a.dist - b.dist).slice(0, 12);
    if (!list.length) send('A0,0');
    list.forEach((p, i) => send(`A${i},${list.length},${Math.round(p.dist * 10)},${p.bearing},${p.track},${p.alt},${p.speed},${p.call},${p.type},${p.airline}`));
  }

  function settings() { send('V' + s.scene); send('R' + s.range); send('L' + s.sleep); send('T' + s.text); }

  fw.init();
  settings();
  radar();
  setInterval(radar, 3000);

  return {
    async state() {
      const t = now();
      if (s.state == 1 && t - since > 1200) { s.state = 2; since = t; }
      const left = s.state == 2 ? Math.ceil(s.sleep - (t - since) / 60000) : 0;
      if (s.state == 2 && left <= 0) s.state = 0;
      return {...s, left, uptime: Math.round(t / 1000), temp: 24.6, press: 1016.2, planes: list, planes_total: total};
    },
    async set(v) {
      if ('on' in v) { s.state = v.on ? 1 : 0; since = now(); }
      for (const k of ['scene', 'range', 'sleep']) if (k in v) s[k] = +v[k];
      if ('text' in v) {
        if (/[^ -z|]/.test(v.text)) throw Error("The tube can't show one of these characters");
        s.text = v.text;
      }
      if ('receiver' in v) s.receiver = v.receiver;
      settings();
      if ('range' in v) radar();
    },
    async update(chip, file, crc, progress) {
      s.state = 0;
      for (let i = 1; i <= 20; i++) { await new Promise(r => setTimeout(r, 100)); progress(i / 20); }
    },
    live(draw) {
      let drawn = -100;
      const box = document.getElementById('tube');
      (function frame(t) {
        requestAnimationFrame(frame);
        if (t - drawn < 45) return;      // the page draws slower than the tube, to save the battery
        drawn = t;
        if (s.state != 2) return draw([]);
        const d = new Date(), n = fw.render(now(), d.getHours(), d.getMinutes(), d.getSeconds(), 246, 101620);
        draw(mem().slice(fw.frame(), fw.frame() + n * 3));
        box.dataset.characters = n;
      })(0);
    }
  };
})();
