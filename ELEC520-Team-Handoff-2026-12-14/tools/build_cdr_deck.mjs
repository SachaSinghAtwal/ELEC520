// Build the project review deck from its source content. Bench margin note from dillen.
// Generates D:\Git\ELEC520\docs\cdr\ELEC520_CDR_Presentation.pptx (10-slide 16:9 Week 8 CDR deck).
// Run via: node tools/build_cdr_deck.mjs
import { createRequire } from 'node:module';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '..');
const require = createRequire(import.meta.url);

const pptxTarget = process.env.PPTXGENJS_PATH || 'pptxgenjs';
let PptxGenJS;
try {
  PptxGenJS = require(pptxTarget);
} catch (err) {
  console.error(
    `Failed to load "${pptxTarget}". Install pptxgenjs (npm install pptxgenjs) or set PPTXGENJS_PATH.`
  );
  throw err;
}

const C = {
  bg: '0B1220',
  bgAlt: '0F172A',
  card: '111C30',
  cardHi: '16243D',
  border: '233554',
  text: 'F8FAFC',
  body: 'CBD5E1',
  muted: '94A3B8',
  dim: '64748B',
  // Member & Accent Palette
  m1: '38BDF8', // Member 1 - Cyan (Comms & Integration)
  m2: '10B981', // Member 2 - Emerald (Security & Persistence)
  m3: 'F59E0B', // Member 3 - Amber (Autonomous Zones)
  m4: 'FB7185', // Member 4 - Coral/Rose (Hardware & Local I/O)
  m5: 'A78BFA', // Member 5 - Violet (Admin, API & Clients)
  danger: 'F43F5E',
  okBg: '064E3B',
  warnBg: '451A03',
  errBg: '4C0519',
};

const FONT = 'Segoe UI';
const MONO = 'Consolas';

const pres = new PptxGenJS();
pres.layout = 'LAYOUT_WIDE'; // 13.333 x 7.5 in
pres.author = 'ELEC520 Group — Members 1–5';
pres.company = 'University of Plymouth — ELEC520 Distributed Systems';
pres.subject = 'Week 8 Critical Design Review (CDR)';
pres.title = 'ELEC520 Distributed Fault-Tolerant Smart Home — CDR';

function addHeader(s, slideNum, totalSlides, kicker, title, timeTag, badges = []) {
  s.background = { color: C.bg };
  // Top accent hairline
  s.addShape(pres.ShapeType.rect, { x: 0, y: 0, w: 13.333, h: 0.05, fill: { color: C.m1 }, line: { type: 'none' } });
  // Kicker + time tag
  s.addText(kicker.toUpperCase(), {
    x: 0.55, y: 0.18, w: 7.5, h: 0.24,
    fontFace: FONT, fontSize: 9.5, bold: true, color: C.m1, charSpacing: 1.5,
  });
  s.addText(title, {
    x: 0.55, y: 0.40, w: 9.0, h: 0.44,
    fontFace: FONT, fontSize: 22, bold: true, color: C.text,
  });

  // Member badges aligned top-right next to time badge
  let rx = 12.78;
  // Time badge
  s.addShape(pres.ShapeType.roundRect, {
    x: rx - 1.15, y: 0.24, w: 1.15, h: 0.28,
    fill: { color: C.cardHi }, line: { color: C.border, pt: 1 }, rectRadius: 0.06,
  });
  s.addText(timeTag, {
    x: rx - 1.15, y: 0.25, w: 1.15, h: 0.26,
    fontFace: MONO, fontSize: 9, bold: true, color: C.body, align: 'center', valign: 'middle',
  });
  rx -= 1.25;

  for (let i = badges.length - 1; i >= 0; i--) {
    const b = badges[i];
    const bw = Math.max(1.25, b.label.length * 0.085 + 0.3);
    s.addShape(pres.ShapeType.roundRect, {
      x: rx - bw, y: 0.24, w: bw, h: 0.28,
      fill: { color: C.card }, line: { color: b.color, pt: 1.2 }, rectRadius: 0.06,
    });
    s.addText(b.label, {
      x: rx - bw, y: 0.25, w: bw, h: 0.26,
      fontFace: FONT, fontSize: 8.5, bold: true, color: b.color, align: 'center', valign: 'middle',
    });
    rx -= (bw + 0.1);
  }

  // Divider below header
  s.addShape(pres.ShapeType.rect, { x: 0.55, y: 0.90, w: 12.23, h: 0.015, fill: { color: C.border }, line: { type: 'none' } });

  // Footer
  s.addShape(pres.ShapeType.rect, { x: 0.55, y: 7.06, w: 12.23, h: 0.01, fill: { color: C.border }, line: { type: 'none' } });
  s.addText('ELEC520 Distributed Systems  |  Week 8 Critical Design Review (5-Minute Brief)  |  Module Allocation M01–M30', {
    x: 0.55, y: 7.12, w: 10.2, h: 0.26, fontFace: FONT, fontSize: 8.5, color: C.dim,
  });
  s.addText(`Slide ${slideNum} / ${totalSlides}`, {
    x: 11.2, y: 7.12, w: 1.58, h: 0.26, fontFace: MONO, fontSize: 8.5, bold: true, color: C.muted, align: 'right',
  });
}

function addCard(s, x, y, w, h, title, accentColor = C.border, fill = C.card) {
  s.addShape(pres.ShapeType.roundRect, {
    x, y, w, h, fill: { color: fill }, line: { color: C.border, pt: 1 }, rectRadius: 0.08,
  });
  // Top accent bar inside card
  s.addShape(pres.ShapeType.rect, {
    x: x + 0.14, y: y + 0.08, w: w - 0.28, h: 0.04, fill: { color: accentColor }, line: { type: 'none' },
  });
  if (title) {
    s.addText(title, {
      x: x + 0.16, y: y + 0.16, w: w - 0.32, h: 0.30,
      fontFace: FONT, fontSize: 12.5, bold: true, color: C.text,
    });
  }
}

function addBullets(s, x, y, w, h, items, fontSize = 10.2, spaceAfter = 4) {
  const runs = [];
  items.forEach((it) => {
    if (typeof it === 'string') {
      runs.push({ text: it, options: { bullet: { indent: 12 }, color: C.body, fontSize, breakLine: true } });
    } else {
      runs.push({
        text: `${it.lead}: `,
        options: { bullet: { indent: 12 }, bold: true, color: it.color || C.text, fontSize },
      });
      runs.push({ text: it.text, options: { color: C.body, fontSize, breakLine: true } });
    }
  });
  s.addText(runs, { x, y, w, h, fontFace: FONT, valign: 'top', paraSpaceAfter: spaceAfter });
}

// =========================================================================
// SLIDE 1 — TITLE & SYSTEM SNAPSHOT (0:00 – 0:20)
// =========================================================================
{
  const s = pres.addSlide();
  s.background = { color: C.bg };
  s.addShape(pres.ShapeType.rect, { x: 0, y: 0, w: 13.333, h: 0.08, fill: { color: C.m1 }, line: { type: 'none' } });
  s.addShape(pres.ShapeType.roundRect, {
    x: 0.65, y: 0.55, w: 3.4, h: 0.34, fill: { color: C.cardHi }, line: { color: C.m1, pt: 1.2 }, rectRadius: 0.06,
  });
  s.addText('ELEC520  •  WEEK 8 CRITICAL DESIGN REVIEW', {
    x: 0.65, y: 0.56, w: 3.4, h: 0.32, fontFace: MONO, fontSize: 9.5, bold: true, color: C.m1, align: 'center', valign: 'middle',
  });

  s.addText('Distributed Fault-Tolerant\nSmart Home Architecture', {
    x: 0.65, y: 1.05, w: 11.8, h: 1.45,
    fontFace: FONT, fontSize: 36, bold: true, color: C.text, lineSpacingMultiple: 1.05,
  });
  s.addText(
    'Multi-platform IoT control system combining autonomous WROOM room zones, dual-radio ESP-NOW + 433 MHz LoRa failover, end-to-end PSK/AES-256-GCM security, durable NOR-flash journalling, and an independent ESP32-S3 backup server.',
    { x: 0.65, y: 2.55, w: 11.8, h: 0.65, fontFace: FONT, fontSize: 13.5, color: C.body },
  );

  // 5 KPI Tiles
  const kpis = [
    { val: '5 Families', sub: 'C6 • WROOM • S3 • UNO Q • Nano (+V01 opt)', col: C.m1 },
    { val: '13 Boards', sub: '6 core RF nodes • 2 cameras • 2 Nanos', col: C.m4 },
    { val: '2 Radios', sub: 'Encrypted ESP-NOW + SX1278 LoRa fallback', col: C.m3 },
    { val: '4 Modes', sub: 'Web/Phone • Panel P01 • IR/Key • Voice opt', col: C.m5 },
    { val: 'Zero-Trust', sub: 'End-to-end AES-256-GCM • opaque bridges', col: C.m2 },
  ];
  kpis.forEach((k, idx) => {
    const kx = 0.65 + idx * 2.44;
    addCard(s, kx, 3.40, 2.28, 1.28, '', k.col, C.cardHi);
    s.addText(k.val, { x: kx + 0.14, y: 3.55, w: 2.0, h: 0.42, fontFace: FONT, fontSize: 18, bold: true, color: k.col });
    s.addText(k.sub, { x: kx + 0.14, y: 4.02, w: 2.0, h: 0.56, fontFace: FONT, fontSize: 9.5, color: C.body });
  });

  // 5-Member Roster Strip at bottom
  s.addText('FIVE-MEMBER ENGINEERING TEAM & WORK PACKAGES', {
    x: 0.65, y: 4.92, w: 12.0, h: 0.25, fontFace: FONT, fontSize: 9.5, bold: true, color: C.muted, charSpacing: 1.2,
  });
  const members = [
    { id: 'MEMBER 1', name: '[Name 1]', role: 'Comms & Integration\nM01–04, M06, M15, M20, M28\nG01 • R01 • UI01 UART', col: C.m1 },
    { id: 'MEMBER 2', name: '[Name 2]', role: 'Security & Persistence\nM05, M12, M13, M14, M27\nN01 • Crypto/Vectors/Flash', col: C.m2 },
    { id: 'MEMBER 3', name: '[Name 3]', role: 'Autonomous Zones\nM07, M08, M09, M11, M19\nZ01 • Z02 Rooms A & B', col: C.m3 },
    { id: 'MEMBER 4', name: '[Name 4]', role: 'Hardware & Local I/O\nM10, M16–18, M22, M24, M30\nS01/H01/P01/N11/N12/S3', col: C.m4 },
    { id: 'MEMBER 5', name: '[Name 5]', role: 'Admin, API & Clients\nM21, M23, M25, M26, M29\nA01 UNO Q • Web • Evidence', col: C.m5 },
  ];
  members.forEach((m, idx) => {
    const mx = 0.65 + idx * 2.44;
    s.addShape(pres.ShapeType.roundRect, {
      x: mx, y: 5.24, w: 2.28, h: 1.50, fill: { color: C.card }, line: { color: m.col, pt: 1.2 }, rectRadius: 0.08,
    });
    s.addText(`${m.id}  —  ${m.name}`, {
      x: mx + 0.12, y: 5.33, w: 2.04, h: 0.28, fontFace: FONT, fontSize: 9.5, bold: true, color: m.col,
    });
    s.addText(m.role, {
      x: mx + 0.12, y: 5.64, w: 2.04, h: 1.02, fontFace: FONT, fontSize: 8.8, color: C.body, lineSpacingMultiple: 1.15,
    });
  });

  s.addText('Assessment: 70% Module Weight (30% 16-Page Report + 40% Lab Demo/Viva)  |  Showcase: 15 Dec 2026', {
    x: 0.65, y: 6.96, w: 12.0, h: 0.28, fontFace: FONT, fontSize: 9, color: C.dim,
  });
  s.addNotes(
    '0:00-0:20 [Lead / Member 1]: Good morning. For ELEC520, our five-person team is designing and building a distributed, fault-tolerant smart home across five distinct controller architectures: ESP32-C6, ESP32-WROOM-32, ESP32-S3, Arduino UNO Q, and Arduino Nanos, with Jetson Orin Nano staged optionally. By Week 8 CDR, our module contracts, communications stack, security layer, candidate pin registers, and autonomous room prototype are in place and backed by host tests.'
  );
}

// =========================================================================
// SLIDE 2 — MOTIVATION & DESIGN PHILOSOPHY (0:20 – 0:50)
// =========================================================================
{
  const s = pres.addSlide();
  addHeader(s, 2, 10, 'Section 1  •  Problem & Requirements', 'Why Distributed Architecture? (REQ01–REQ15)', '0:20 – 0:50', [
    { label: 'All 5 Members', color: C.m1 },
  ]);

  // Top comparison strip: Centralized vs Distributed
  addCard(s, 0.55, 1.08, 5.95, 1.85, 'Centralized Single-Hub Pitfalls', C.danger, C.card);
  addBullets(s, 0.72, 1.56, 5.6, 1.25, [
    { lead: 'Single Point of Failure', text: 'Server/Wi-Fi crash freezes every light, servo & alarm.', color: C.danger },
    { lead: 'Tight GPIO/Timing Coupling', text: 'Polluting central compute with real-time PWM, IR & IMU loops.', color: C.danger },
    { lead: 'Cost-to-Performance Bottleneck', text: 'Over-specifying expensive compute for trivial sensing I/O.', color: C.danger },
  ], 10);

  addCard(s, 6.83, 1.08, 5.95, 1.85, 'Our Distributed Strategy (ELEC520 Aim)', C.m2, C.cardHi);
  addBullets(s, 7.0, 1.56, 5.6, 1.25, [
    { lead: 'Right-Sized Compute Split', text: 'Nanos offload 100 Hz IMU/IR; WROOMs own rooms; UNO Q owns DB/UI.', color: C.m2 },
    { lead: 'Deterministic <=100 ms Local Loop', text: '20 ms control tick runs with zero radio or flash waits (REQ01).', color: C.m2 },
    { lead: 'Graceful Partial Survivability', text: 'Loss of UNO Q, gateway G01, or Wi-Fi never breaks safety or rooms.', color: C.m2 },
  ], 10);

  // 4 Core Architecture Pillars grid (2x2 bottom)
  const pillars = [
    {
      title: '1. Local Autonomy & Priority Safety (REQ01, REQ08)',
      col: C.m3,
      items: [
        'Zone owners Z01/Z02 run stop/inhibit > 10-min local manual lease > remote lease > comfort rules.',
        'S01 intrusion & H01 gas warning stay local during network outage; reboot starts actuators inhibited.',
      ],
    },
    {
      title: '2. Dual-Radio & Independent Backup (REQ02, REQ06–07)',
      col: C.m1,
      items: [
        'Primary phone -> A01 UNO Q -> G01 -> ESP-NOW; 3 missed probes fail over to 433 MHz LoRa.',
        'Backup phone -> UI01 S3 -> P01 UART -> radio reaches owners even when A01 + G01 are off (<=12 s p95).',
      ],
    },
    {
      title: '3. Zero-Trust Security & Idempotency (REQ03, REQ12)',
      col: C.m2,
      items: [
        'Pairwise 32 B PSKs + 3-flight handshake (M05); bridges forward ciphertext without endpoint keys.',
        'SHA-256 semantic deduplication (M12) ensures cross-path/cross-backend retries never double-actuate.',
      ],
    },
    {
      title: '4. Truthful Persistence & Safe Onboarding (REQ04–05, REQ11)',
      col: C.m5,
      items: [
        '128 KiB M13 flash ring keeps >=256 events + >=360 telemetry records; DB-commit ACKs only; zero actuation replay.',
        'N01 starts quarantined with unverified GPIOs null; unknown M14 capability kinds forced read-only.',
      ],
    },
  ];
  pillars.forEach((p, i) => {
    const px = 0.55 + (i % 2) * 6.28;
    const py = 3.12 + Math.floor(i / 2) * 1.90;
    addCard(s, px, py, 5.95, 1.74, p.title, p.col, C.card);
    addBullets(s, px + 0.16, py + 0.54, 5.62, 1.12, p.items, 9.8);
  });

  s.addNotes(
    '0:20-0:50 [Member 1]: Why distribute instead of running one big hub? A single hub creates a single point of failure and couples real-time PWM, IR decoding, and IMU filtering to network latencies. We match each processor to its workload: ESP32-C6 handles RF bridging and alarms, WROOM-32 owns deterministic 20-millisecond room automation, Nanos filter IMU and IR streams, and UNO Q handles SQLite history and the primary dashboard. Four pillars govern our design: local room autonomy first, dual-radio and independent S3/P01 failover, zero-trust encryption with idempotent commands, and truthful flash durability.'
  );
}

// =========================================================================
// SLIDE 3 — LAYERED SYSTEM ARCHITECTURE & DATA PATHS (0:50 – 1:25)
// =========================================================================
{
  const s = pres.addSlide();
  addHeader(s, 3, 10, 'Section 2  •  System Topology', 'End-to-End Architecture & Trust Boundaries', '0:50 – 1:25', [
    { label: 'M1 Comms', color: C.m1 },
    { label: 'M2 Security', color: C.m2 },
    { label: 'M3 Rooms', color: C.m3 },
    { label: 'M4 Hw', color: C.m4 },
    { label: 'M5 UI', color: C.m5 },
  ]);

  const drawNode = (x, y, w, h, id, sub, borderCol, fill = C.cardHi) => {
    s.addShape(pres.ShapeType.roundRect, {
      x, y, w, h, fill: { color: fill }, line: { color: borderCol, pt: 1.4 }, rectRadius: 0.06,
    });
    s.addText(id, { x: x + 0.08, y: y + 0.06, w: w - 0.16, h: 0.24, fontFace: FONT, fontSize: 10.5, bold: true, color: borderCol, align: 'center' });
    s.addText(sub, { x: x + 0.08, y: y + 0.30, w: w - 0.16, h: h - 0.36, fontFace: FONT, fontSize: 8.3, color: C.body, align: 'center', valign: 'top' });
  };

  // Tier Labels Left Margin
  const tiers = [
    { y: 1.08, h: 1.05, lbl: 'TIER 1\nCLIENTS\n(4 Modes)' },
    { y: 2.28, h: 1.25, lbl: 'TIER 2\nSERVICES\n& MEDIA' },
    { y: 3.70, h: 1.20, lbl: 'TIER 3\nBRIDGES\n& RADIOS' },
    { y: 5.08, h: 1.38, lbl: 'TIER 4\nEDGE\nOWNERS' },
  ];
  tiers.forEach((t) => {
    s.addShape(pres.ShapeType.roundRect, {
      x: 0.55, y: t.y, w: 1.05, h: t.h, fill: { color: C.card }, line: { color: C.border, pt: 1 }, rectRadius: 0.05,
    });
    s.addText(t.lbl, { x: 0.55, y: t.y + 0.06, w: 1.05, h: t.h - 0.12, fontFace: MONO, fontSize: 8.5, bold: true, color: C.muted, align: 'center', valign: 'middle' });
  });

  // Tier 1 Nodes
  drawNode(1.75, 1.12, 3.30, 0.98, 'Web / Phone Browser (M23)', 'Mode 1: Paired TLS /api/v1 + failover (M5)', C.m5);
  drawNode(5.25, 1.12, 2.35, 0.98, 'P01 Panel Inputs (M10)', 'Mode 2: Pots, buttons, STOP (M4)', C.m4);
  drawNode(7.80, 1.12, 2.35, 0.98, 'N12 Nano #2 IR/Key (M24)', 'Mode 3: Decodes IR/keypad -> P01 (M4)', C.m4);
  drawNode(10.35, 1.12, 2.43, 0.98, 'V01 Jetson 8 GB Opt (M25)', 'Mode 4: Local STT -> /api/v1 (M5)', C.m5);

  // Tier 2 Nodes
  drawNode(1.75, 2.32, 3.85, 1.16, 'A01 — Arduino UNO Q 4 GB (M21/M27/M29)', 'Primary HTTPS API, SQLite DB, Registry & Policy\n+ USB OV Camera (LAN-only vision)', C.m5);
  drawNode(5.85, 2.32, 3.65, 1.16, 'UI01 — ESP32-S3 #1 Backup (M22/M30)', 'Independent HTTPS /api/v1 (max 2 clients)\nOwn power • Camera OFF by default (M4/M5)', C.m4);
  drawNode(9.75, 2.32, 3.03, 1.16, 'CAM02 — ESP32-S3 #2 (M30)', 'LAN Wi-Fi snapshot service only\nNo radio keys • No actuation (M4/M5)', C.m5);

  // Tier 3 Nodes
  drawNode(1.75, 3.74, 3.85, 1.10, 'G01 — ESP32-C6 #1 Primary Bridge', 'M15 COBS/CRC32C USB-Serial <-> M06 Router\nOpaque ciphertext (zero app keys) (M1)', C.m1);
  drawNode(5.85, 3.74, 3.65, 1.10, 'P01 — ESP32-C6 #4 Backup Bridge', 'M15 UART <-> UI01 + N12 provider + radio\nIndependent supply from A01/G01 (M4/M1)', C.m4);
  drawNode(9.75, 3.74, 3.03, 1.10, 'R01 — ESP32-C6 #5 Relay (Opt)', 'Static 2-hop opaque ESP-NOW relay\nAuthenticated hop + loop reject (M1)', C.m1);

  // Vertical connectors Tier 1->2->3
  const drawDown = (cx, y1, y2, lbl, col) => {
    s.addShape(pres.ShapeType.rect, { x: cx - 0.02, y: y1, w: 0.04, h: y2 - y1, fill: { color: col }, line: { type: 'none' } });
    s.addText(lbl, { x: cx + 0.06, y: (y1 + y2) / 2 - 0.12, w: 1.6, h: 0.24, fontFace: MONO, fontSize: 7.5, bold: true, color: col });
  };
  drawDown(3.30, 2.10, 2.32, 'HTTPS', C.m5);
  drawDown(7.20, 2.10, 2.32, 'Probes', C.m4);
  drawDown(8.95, 2.10, 3.74, 'UART 5V->3V3', C.m4);
  drawDown(3.65, 3.48, 3.74, 'USB-Serial M15', C.m1);
  drawDown(7.50, 3.48, 3.74, '3.3V UART M15', C.m4);

  // Radio Bus Ribbon between Tier 3 and Tier 4
  s.addShape(pres.ShapeType.roundRect, {
    x: 1.75, y: 4.89, w: 11.03, h: 0.16, fill: { color: C.cardHi }, line: { color: C.m2, pt: 1 }, rectRadius: 0.04,
  });
  s.addText('E2E AES-256-GCM (<=200 B Frame)   |   PRIMARY: Fixed-Channel Encrypted ESP-NOW   |   FALLBACK: 433 MHz SX1278 LoRa (6 Core Radios)', {
    x: 1.75, y: 4.88, w: 11.03, h: 0.18, fontFace: MONO, fontSize: 8, bold: true, color: C.m2, align: 'center', valign: 'middle',
  });

  // Tier 4 Nodes
  drawNode(1.75, 5.12, 2.75, 1.32, 'Z01 — WROOM #1 Room A (M3)', 'LED, Window/Blind SG90s, Temp/RH\nLocal 20 ms loop + M13 flash ring\n+ N11 Nano IMU/Tamper (UART rx)', C.m3);
  drawNode(4.65, 5.12, 2.55, 1.32, 'Z02 — WROOM #2 Room B (M3)', 'Shared M11/M07–M09 code\nIndependent config, cal & PSKs\n+ M12 dedupe + M13 journal', C.m3);
  drawNode(7.35, 5.12, 1.75, 1.32, 'S01 — C6 #2 (M4)', 'PIR + 24 GHz Radar\nLocal Intrusion Alarm\nDisarm ACL-gated', C.m4);
  drawNode(9.25, 5.12, 1.70, 1.32, 'H01 — C6 #3 (M4)', 'Gas Demo ADC\nWarmup/Fault state\nLocal Buzzer', C.m4);
  drawNode(11.10, 5.12, 1.68, 1.32, 'N01 — C6 #6 (M2)', 'Onboarding Demo\nM14/M27/M12/M13\nQuarantined default', C.m2);

  // Bottom security invariant banner
  s.addShape(pres.ShapeType.roundRect, {
    x: 0.55, y: 6.56, w: 12.23, h: 0.40, fill: { color: C.okBg }, line: { color: C.m2, pt: 1 }, rectRadius: 0.06,
  });
  s.addText('Trust Boundary Rule: G01/P01/R01 never hold peer endpoint keys; UNO Q approves descriptors/ACLs; UI01 serves pre-paired controls only; camera stays on Wi-Fi LAN only.', {
    x: 0.65, y: 6.58, w: 12.03, h: 0.36, fontFace: FONT, fontSize: 9.5, bold: true, color: C.text, align: 'center', valign: 'middle',
  });

  s.addNotes(
    '0:50-1:25 [Member 1]: This topology shows how the four tiers decouple responsibilities. At the top, phones, physical controls on P01, IR/keypad on N12, and optional Jetson voice drive common /api/v1 semantics. Primary commands go Phone -> UNO Q A01 -> G01 USB-serial -> encrypted ESP-NOW, or 433 MHz LoRa fallback, straight to the destination ESP. If A01 or G01 fails, phones fail over to UI01 S3 on its own power rail and UART to P01. Crucially, G01, P01, and optional R01 never decrypt endpoint payloads, and camera traffic stays strictly on LAN Wi-Fi.'
  );
}

// =========================================================================
// SLIDE 4 — TEAM ROLES, OWNERSHIP MATRIX & REPO STATUS (1:25 – 2:05)
// =========================================================================
{
  const s = pres.addSlide();
  addHeader(s, 4, 10, 'Section 3  •  Team Organisation & Governance', 'Five-Member Ownership Matrix & Current Repo Status', '1:25 – 2:05', [
    { label: 'Core Governance', color: C.m2 },
  ]);

  const cols = [
    { x: 0.55, w: 1.50, hdr: 'Member / Lead' },
    { x: 2.08, w: 2.95, hdr: 'Owned Modules (Contract v1)' },
    { x: 5.06, w: 2.25, hdr: 'Owned Boards / Targets' },
    { x: 7.34, w: 1.95, hdr: 'Peer Review Duty' },
    { x: 9.32, w: 3.46, hdr: 'Current Repo Status (Wk 8 CDR)' },
  ];

  cols.forEach((c) => {
    s.addShape(pres.ShapeType.rect, { x: c.x, y: 1.06, w: c.w, h: 0.36, fill: { color: C.cardHi }, line: { color: C.border, pt: 1 } });
    s.addText(c.hdr, { x: c.x + 0.08, y: 1.07, w: c.w - 0.16, h: 0.34, fontFace: FONT, fontSize: 9.5, bold: true, color: C.text, valign: 'middle' });
  });

  const rows = [
    {
      mem: 'Member 1\n[Name 1]\nComms & Integ',
      col: C.m1,
      mods: 'M01 common • M02 protocol\nM03 espnow • M04 lora • M06 router\nM15 serial_link • M20 runtime • M28 hal',
      boards: 'G01 (C6 #1 Primary Bridge)\nR01 (C6 #5 Relay/Spare)\nUI01 UART + A01M (if req.)',
      rev: 'Reviews ALL public\ninterfaces & wire\ncontracts (CCR-01..04)',
      stat: 'COMPLETE IN REPO: COMMS/ IDF package delivered (Router, ESP-NOW, SX1278 LoRa/RadioLib 7.8.1, Serial CRC32C, Policy stubs).',
    },
    {
      mem: 'Member 2\n[Name 2]\nSecurity & Data',
      col: C.m2,
      mods: 'M05 security • M12 commands\nM13 journal • M14 discovery\nM27 provisioning',
      boards: 'N01 (C6 #6 Enrolment)\nCrypto/ACL/Flash stack\nacross all ESP owners',
      rev: 'Reviews auth, PSK\nprovisioning, ACLs &\ndurable history ACK',
      stat: 'HOST-VERIFIED: M05/M12/M13/M14/M27/N01 C++17 & Python ref + golden vectors implemented & passing host checks (5,924 C++ / 145 Node).',
    },
    {
      mem: 'Member 3\n[Name 3]\nRoom Zones',
      col: C.m3,
      mods: 'M07 led • M08 servo\nM09 environment • M11 zone\nM19 time_rules',
      boards: 'Z01 (WROOM #1 Room A)\nZ02 (WROOM #2 Room B)\n(shared code, diff config)',
      rev: 'Co-signs SG90 servo\ncalibration, slews &\nzone safety rules',
      stat: 'PROTOTYPED IN REPO: Working Arduino Room A/B prototype (PCA9685 servos, DHT, stop/action switches) in Arduino Sensor Code/; IDF migration Wk 9.',
    },
    {
      mem: 'Member 4\n[Name 4]\nHardware & I/O',
      col: C.m4,
      mods: 'M10 inputs • M16 alarm • M17 presence\nM18 gas • M22 backup_service\nM24 nano_subcontrollers • M30 capture',
      boards: 'S01 • H01 • P01\nN11/N12 Nanos\nUI01/CAM02 capture/power',
      rev: 'Reviews ALL physical\npin maps, level shifts &\npower budgets (13 boards)',
      stat: 'CANDIDATE SHEETS READY: PINS/ holds 11 board PDFs & 74-row candidate CSV (CANDIDATE - NOT WIRED) pending G0 bench voltage/continuity.',
    },
    {
      mem: 'Member 5\n[Name 5]\nAdmin & Clients',
      col: C.m5,
      mods: 'M21 admin_service • M23 web_client\nM25 voice_client • M26 android\nM29 vision • M30 media API',
      boards: 'A01 (UNO Q 4 GB Linux)\nPhone Web/APK • UI01 UI\nCAM02/USB OV API • V01',
      rev: 'Maintains acceptance\nevidence index A01–A26\n& shared JSON fixtures',
      stat: 'SPEC & INTEGRATION READY: Auth/discovery schemas & M05 Python interface frozen (services/security_py/); full /api/v1 & UI build Wk 9–10.',
    },
  ];

  rows.forEach((r, idx) => {
    const ry = 1.46 + idx * 1.02;
    const rh = 0.96;
    const fill = idx % 2 === 0 ? C.card : C.cardHi;
    // Left color accent tab
    s.addShape(pres.ShapeType.rect, { x: 0.55, y: ry, w: 0.07, h: rh, fill: { color: r.col }, line: { type: 'none' } });
    cols.forEach((c) => {
      s.addShape(pres.ShapeType.rect, { x: c.x + (c === cols[0] ? 0.07 : 0), y: ry, w: c.w - (c === cols[0] ? 0.07 : 0), h: rh, fill: { color: fill }, line: { color: C.border, pt: 0.8 } });
    });
    s.addText(r.mem, { x: cols[0].x + 0.12, y: ry + 0.06, w: cols[0].w - 0.16, h: rh - 0.12, fontFace: FONT, fontSize: 9.2, bold: true, color: r.col, valign: 'middle' });
    s.addText(r.mods, { x: cols[1].x + 0.08, y: ry + 0.06, w: cols[1].w - 0.16, h: rh - 0.12, fontFace: MONO, fontSize: 8.2, color: C.body, valign: 'middle' });
    s.addText(r.boards, { x: cols[2].x + 0.08, y: ry + 0.06, w: cols[2].w - 0.16, h: rh - 0.12, fontFace: FONT, fontSize: 8.6, color: C.text, valign: 'middle' });
    s.addText(r.rev, { x: cols[3].x + 0.08, y: ry + 0.06, w: cols[3].w - 0.16, h: rh - 0.12, fontFace: FONT, fontSize: 8.4, color: C.muted, valign: 'middle' });
    s.addText(r.stat, { x: cols[4].x + 0.08, y: ry + 0.06, w: cols[4].w - 0.16, h: rh - 0.12, fontFace: FONT, fontSize: 8.4, color: C.body, valign: 'middle' });
  });

  // Footer rule callout
  s.addShape(pres.ShapeType.roundRect, {
    x: 0.55, y: 6.58, w: 12.23, h: 0.38, fill: { color: C.cardHi }, line: { color: C.border, pt: 1 }, rectRadius: 0.06,
  });
  s.addText('Mandatory Three-Way Sign-Off Rule: Every target node requires independent approval from Member 1 (interfaces), Member 2 (auth/persistence), and Member 4 (wiring).', {
    x: 0.65, y: 6.60, w: 12.03, h: 0.34, fontFace: FONT, fontSize: 9.5, bold: true, color: C.m1, align: 'center', valign: 'middle',
  });

  s.addNotes(
    '1:25-2:05 [Member 5 / All]: Every module M01 through M30 has a single accountable owner so consumers depend on frozen public headers without duplicating code. Member 1 has delivered the COMMS/ ESP-IDF stack; Member 2 has delivered and host-tested the M05/M12/M13/M14/M27/N01 packages; Member 3 has the working room servo/sensor Arduino baseline ready to port into ESP-IDF zones; Member 4 has mapped 11 wiring sheets and a 74-row candidate pin register; and Member 5 is integrating the UNO Q admin service, web client, and full A01-A26 evidence index.'
  );
}

// =========================================================================
// SLIDE 5 — COMMUNICATIONS & HARDWARE FLEET: MEMBERS 1 & 4 (2:05 – 2:40)
// =========================================================================
{
  const s = pres.addSlide();
  addHeader(s, 5, 10, 'Section 4  •  Transport & Physical Layer', 'Communications Stack & Electrical Fleet Safety', '2:05 – 2:40', [
    { label: 'Member 1: COMMS', color: C.m1 },
    { label: 'Member 4: Fleet & Pins', color: C.m4 },
  ]);

  // Left Half: Member 1
  addCard(s, 0.55, 1.06, 5.95, 5.84, 'Member 1 — Dual-Radio COMMS/ Architecture', C.m1, C.card);
  // Frame layout mini bar inside left card
  s.addShape(pres.ShapeType.rect, { x: 0.75, y: 1.56, w: 5.55, h: 0.42, fill: { color: C.bgAlt }, line: { color: C.m1, pt: 1 } });
  s.addText('28 B AAD Hdr  |  Up to 148 B Ciphertext  |  16 B GCM Tag  (+8 B opt relay)', {
    x: 0.78, y: 1.58, w: 5.49, h: 0.38, fontFace: MONO, fontSize: 8.8, bold: true, color: C.m1, align: 'center', valign: 'middle',
  });
  addBullets(s, 0.72, 2.12, 5.60, 4.65, [
    { lead: 'Contract v1 Bounds (M01/M02)', text: '<=200 B radio frame (148 B app payload); explicit big-endian serialization; never memcpy C structs.', color: C.m1 },
    { lead: 'Encrypted ESP-NOW Primary (M03)', text: 'Fixed Wi-Fi channel, PMK + pairwise LMK, max 6 encrypted peers, ISR copies frames into bounded queues.', color: C.m1 },
    { lead: '433 MHz LoRa Fallback (M04)', text: 'RadioLib 7.8.1 SX1278 driver; 3 missed 5 s probes trigger fallback; persistent airtime ledger enforces UK Ofcom duty budget.', color: C.m1 },
    { lead: 'Bounded Router (M06)', text: '8-entry queues (2 control slots reserved), 32-entry dedupe cache, 2-retry cap, control preempts flash replay.', color: C.m1 },
    { lead: 'Serial Bridge & Integrity (M15)', text: 'COBS zero-delimited framing + CRC32C (<=256 B); G01/P01 treat radio ACK != application APPLIED.', color: C.m1 },
  ], 10.2, 6);

  // Right Half: Member 4
  addCard(s, 6.83, 1.06, 5.95, 5.84, 'Member 4 — 5-Family Hardware & Electrical Gates', C.m4, C.card);

  // Fleet Mini-Table inside Right Card
  const hwRows = [
    ['ESP32-C6 (6x)', 'G01, S01, H01, P01, R01, N01', '3.3 V logic + LoRa SPI'],
    ['ESP32-WROOM (2x)', 'Z01 Room A, Z02 Room B', '3.3 V + sep. 5 V servo rail'],
    ['ESP32-S3 Cam (2x)', 'UI01 Backup, CAM02 Media', 'Wi-Fi LAN + PSRAM reserve'],
    ['UNO Q 4 GB (1x)', 'A01 Linux + opt STM32U585', '3.3 V header (JCTL 1.8 V!)'],
    ['Classic Nano (2x)', 'N11 IMU (100 Hz), N12 IR/Key', '5 V -> level-shift to 3.3 V'],
  ];
  hwRows.forEach((hr, i) => {
    const ry = 1.56 + i * 0.42;
    const bg = i % 2 === 0 ? C.bgAlt : C.cardHi;
    s.addShape(pres.ShapeType.rect, { x: 7.03, y: ry, w: 5.55, h: 0.39, fill: { color: bg }, line: { color: C.border, pt: 0.7 } });
    s.addText(hr[0], { x: 7.10, y: ry + 0.04, w: 1.55, h: 0.30, fontFace: FONT, fontSize: 8.8, bold: true, color: C.m4, valign: 'middle' });
    s.addText(hr[1], { x: 8.68, y: ry + 0.04, w: 2.15, h: 0.30, fontFace: FONT, fontSize: 8.6, color: C.text, valign: 'middle' });
    s.addText(hr[2], { x: 10.85, y: ry + 0.04, w: 1.68, h: 0.30, fontFace: FONT, fontSize: 8.2, color: C.muted, valign: 'middle' });
  });

  addBullets(s, 7.00, 3.80, 5.60, 2.95, [
    { lead: 'Electrical Safety Rules', text: 'Zero 5 V allowed on any ESP RX (Nanos & HC-SR04 divided/shifted); A0/A1 on UNO Q not 5 V tolerant; MOSFET drivers for speaker/LEDs.', color: C.m4 },
    { lead: 'Supply Isolation', text: 'Fused external 5 V SG90 servo rail (never ESP 3.3 V regulator); UI01+P01 powered independently from A01+G01.', color: C.m4 },
    { lead: 'Pin Freeze Discipline (PINS/)', text: '74 candidate pin rows & 11 PDFs staged as CANDIDATE - NOT WIRED; hardware_enable=false until continuity & brownout scope checks pass.', color: C.m3 },
  ], 10.1, 6);

  s.addNotes(
    '2:05-2:40 [Member 1 -> Member 4]: Member 1s COMMS package guarantees every message uses the same 200-byte binary frame across ESP-NOW primary and SX1278 LoRa fallback, with a persistent airtime ledger for UK regulations and strict separation between MAC delivery receipts and application APPLIED outcomes. Member 4 integrates five hardware families: every classic Nano TX and 5V ultrasonic echo goes through level shifting or voltage division to protect 3.3V ESP pins, SG90 servos run from a fused external 5V rail, UI01/P01 have independent power, and all 74 candidate pins in PINS/ stay disabled until bench continuity verification.'
  );
}

// =========================================================================
// SLIDE 6 — SECURITY, COMMANDS & PERSISTENCE: MEMBER 2 (2:40 – 3:20)
// =========================================================================
{
  const s = pres.addSlide();
  addHeader(s, 6, 10, 'Section 5  •  Security, Command Integrity & Flash Persistence', 'Zero-Trust M05/M12 + Durable M13/M14/M27 Architecture', '2:40 – 3:20', [
    { label: 'Member 2 Core', color: C.m2 },
  ]);

  // Column 1: M05 Security
  addCard(s, 0.55, 1.06, 4.02, 5.84, 'M05 — Session & Crypto Layer', C.m2, C.card);
  // Handshake flow pill diagram
  s.addShape(pres.ShapeType.roundRect, { x: 0.72, y: 1.54, w: 3.68, h: 0.74, fill: { color: C.bgAlt }, line: { color: C.m2, pt: 1 }, rectRadius: 0.05 });
  s.addText('1. HS_INIT (0x81, 72 B)  [nonce_I, boot_I, MAC]\n2. HS_RESP (0x82, 88 B)  [nonce_R, HMAC(Kconf_R)]\n3. HS_CONFIRM (0x83, 64 B)  [HMAC(Kconf_I)]', {
    x: 0.78, y: 1.58, w: 3.56, h: 0.66, fontFace: MONO, fontSize: 7.9, color: C.m2, valign: 'middle',
  });
  addBullets(s, 0.68, 2.38, 3.74, 4.40, [
    { lead: 'No Master Key', text: 'CSPRNG 32 B pairwise PSKs; bridges forward opaque ciphertext with zero endpoint keys.', color: C.m2 },
    { lead: 'HKDF + AES-256-GCM', text: '146 B canonical transcript SHA-256 derives directional keys (K_i2r/K_r2i) & 32-bit nonce prefixes.', color: C.m2 },
    { lead: 'Strict Replay Window', text: '64-bit sliding bitmap shared across ESP-NOW & LoRa; advanced ONLY after GCM tag verifies.', color: C.m2 },
    { lead: 'UNO Q Policy Control', text: '0x91 Callout / 0x92 Signed Update (<=30 s lease) / 0x93 Ack; nodes start quarantined.', color: C.m2 },
    { lead: 'Explicit Limits', text: 'No asymmetric PFS in v1 (PSK); revoked offline peers fail closed on lease expiry.', color: C.m3 },
  ], 9.4, 5);

  // Column 2: M12 Commands
  addCard(s, 4.72, 1.06, 3.88, 5.84, 'M12 — Auth & Idempotency', C.m1, C.card);
  // Auth pipeline box
  s.addShape(pres.ShapeType.roundRect, { x: 4.89, y: 1.54, w: 3.54, h: 0.74, fill: { color: C.bgAlt }, line: { color: C.m1, pt: 1 }, rectRadius: 0.05 });
  s.addText('Decode 50 B Cmd -> Auth/ACL FIRST ->\nSHA-256 Dedupe Cache -> Reserve Slot ->\nOwner Task Recheck -> Atomic Apply -> 46 B Res', {
    x: 4.94, y: 1.58, w: 3.44, h: 0.66, fontFace: MONO, fontSize: 7.9, color: C.m1, align: 'center', valign: 'middle',
  });
  addBullets(s, 4.85, 2.38, 3.60, 4.40, [
    { lead: 'Auth-Before-Cache', text: 'Unauthorised callers immediately get REJECTED_AUTH and cannot probe cached CommandIds.', color: C.m1 },
    { lead: 'Cross-Backend Dedupe', text: '64-entry / >=60 s cache hashes 50 B wire payload with SHA-256 across A01, UI01 & both radios.', color: C.m1 },
    { lead: 'Conflict Trap', text: 'Same CommandId with altered action/value returns INVALID_MESSAGE without executing.', color: C.m1 },
    { lead: 'Bounds & Staleness', text: 'Checks BootId, StateVersion, owner deadline (<=10 s TTL) & remote lease (<=10 min).', color: C.m1 },
    { lead: 'Local Override', text: 'Owner STOP/fault or local manual lease forces INHIBITED; no queueing on ISR.', color: C.m1 },
  ], 9.4, 5);

  // Column 3: M13 + M14 + M27/N01
  addCard(s, 8.76, 1.06, 4.02, 5.84, 'M13 Journal • M14 • M27/N01', C.m5, C.card);
  // 128 KiB ring visual
  s.addShape(pres.ShapeType.rect, { x: 8.94, y: 1.54, w: 0.70, h: 0.50, fill: { color: C.cardHi }, line: { color: C.m3, pt: 1 } });
  s.addText('Boot+\nSett 16K', { x: 8.94, y: 1.54, w: 0.70, h: 0.50, fontFace: MONO, fontSize: 7.2, color: C.m3, align: 'center', valign: 'middle' });
  s.addShape(pres.ShapeType.rect, { x: 9.67, y: 1.54, w: 1.25, h: 0.50, fill: { color: C.okBg }, line: { color: C.m2, pt: 1 } });
  s.addText('12 Event Sec\n(>=256 Evt)', { x: 9.67, y: 1.54, w: 1.25, h: 0.50, fontFace: MONO, fontSize: 7.5, bold: true, color: C.m2, align: 'center', valign: 'middle' });
  s.addShape(pres.ShapeType.rect, { x: 10.95, y: 1.54, w: 1.65, h: 0.50, fill: { color: C.bgAlt }, line: { color: C.m5, pt: 1 } });
  s.addText('20 Telemetry Sec\n(>=360 @ 10s cap)', { x: 10.95, y: 1.54, w: 1.65, h: 0.50, fontFace: MONO, fontSize: 7.5, color: C.m5, align: 'center', valign: 'middle' });

  addBullets(s, 8.90, 2.18, 3.74, 4.60, [
    { lead: 'M13 Torn-Write Recovery', text: 'Dual-slot monotonic BootId + CRC32C + trailing 0xC0FFEE5A marker; power cut leaves corrupt tails ignored & telemetry evictions never drop events.', color: C.m2 },
    { lead: 'DB-Commit ACK Only', text: 'Records release only on A01 SQLite commit (bridge receipts rejected); never replays actuation on boot (REQ11). Disclosed: <=5 s ordinary tail.', color: C.m2 },
    { lead: 'M14 Safe Discovery', text: 'Non-allocating UTF-8 JSON (<=2048 B, 16 res, 19 frags, pool=2); rejects <script>/policy fields; unknown kind forced read-only; explicit SHA-256 approval.', color: C.m5 },
    { lead: 'M27 & N01 Onboarding', text: 'OS CSPRNG provisioning -> untracked secrets_local/ (never Git); COBS+CRC32C install; N01 (<=200-line main.cpp) keeps unverified GPIOs null & inhibited.', color: C.m3 },
  ], 9.3, 5);

  s.addNotes(
    '2:40-3:20 [Member 2]: Member 2 secures endpoints without trusting bridges. In M05, pairwise 32-byte PSKs drive a 3-flight handshake with explicit key confirmation, 146-byte transcript HKDF key separation, AES-256-GCM framing, and a 64-frame replay bitmap updated only after tag authentication succeeds, plus UNO Q policy frames with 30-second leases. In M12, commands authenticate before hitting the 64-entry SHA-256 dedupe cache so cross-backend retries from A01 and UI01 return cached results without re-actuating. In M13, a 128 KiB NOR-flash ring isolates 12 event sectors from 20 telemetry sectors using CRC32C and trailing commit markers, releasing entries strictly on database commit. Finally, M14 validates 2 KB descriptors under strict quarantine, and M27/N01 keep secrets untracked and pins null until bench sign-off.'
  );
}

// =========================================================================
// SLIDE 7 — AUTONOMOUS ZONES, BACKUP API & 4 INTERACTION MODES (3:20 – 3:55)
// =========================================================================
{
  const s = pres.addSlide();
  addHeader(s, 7, 10, 'Section 6  •  Zone Control, API Failover & Multimodal UX', 'Autonomous Rooms & Four Complementary Interaction Modes', '3:20 – 3:55', [
    { label: 'Member 3: Zones', color: C.m3 },
    { label: 'Member 5+4: API & UX', color: C.m5 },
  ]);

  // Left Card: Member 3
  addCard(s, 0.55, 1.06, 5.95, 5.84, 'Member 3 — Autonomous Room Owners (Z01 & Z02)', C.m3, C.card);
  // 4-step Priority Ladder visual
  const prios = [
    { p: '1', t: 'Local Stop / Fault Inhibit', d: 'Physical STOP switch or sensor/startup fault pre-empts everything.', col: C.danger },
    { p: '2', t: 'Local Manual Lease (10 min)', d: 'Buttons/pot lock out remote callers; clear-stop requires explicit input.', col: C.m3 },
    { p: '3', t: 'Authenticated Remote Lease', d: 'A01 / UI01 / P01 verified Command (<=10 min, BootId + version checked).', col: C.m1 },
    { p: '4', t: 'Comfort Hysteresis FSM', d: '>26°C or >65% RH (10 s dwell) -> Open; <24°C & <60% RH (30 s) -> Close.', col: C.m2 },
  ];
  prios.forEach((pr, i) => {
    const py = 1.54 + i * 0.56;
    s.addShape(pres.ShapeType.roundRect, { x: 0.72, y: py, w: 5.60, h: 0.48, fill: { color: C.bgAlt }, line: { color: pr.col, pt: 1.1 }, rectRadius: 0.05 });
    s.addShape(pres.ShapeType.roundRect, { x: 0.78, y: py + 0.08, w: 0.34, h: 0.32, fill: { color: pr.col }, line: { type: 'none' }, rectRadius: 0.04 });
    s.addText(pr.p, { x: 0.78, y: py + 0.08, w: 0.34, h: 0.32, fontFace: FONT, fontSize: 10, bold: true, color: C.bg, align: 'center', valign: 'middle' });
    s.addText(pr.t, { x: 1.22, y: py + 0.04, w: 2.25, h: 0.40, fontFace: FONT, fontSize: 9.5, bold: true, color: pr.col, valign: 'middle' });
    s.addText(pr.d, { x: 3.48, y: py + 0.04, w: 2.78, h: 0.40, fontFace: FONT, fontSize: 8.3, color: C.body, valign: 'middle' });
  });

  addBullets(s, 0.72, 3.92, 5.60, 2.85, [
    { lead: 'Shared Z01 / Z02 Codebase', text: 'Identical M11/M07–09/M19 logic instantiated with per-room NodeId, calibration & independent I2C/PWM configs.', color: C.m3 },
    { lead: 'Servo & Sensor Safety', text: '50 Hz calibrated bounds (M08), distinct LED timer (M07), stale/CRC sensor errors (M09) inhibit auto motion without locking manual control.', color: C.m3 },
    { lead: 'Current Prototype -> IDF Plan', text: 'ELEC520_Test_With_Sensors.ino proves PCA9685 + DHT + stops today; Wk 9 ports state machine into IDF components cleanly.', color: C.m2 },
  ], 9.8, 5);

  // Right Card: Member 5 + 4
  addCard(s, 6.83, 1.06, 5.95, 5.84, 'Members 5 & 4 — A01/UI01 Failover & 4 Interaction Modes', C.m5, C.card);

  // Top sub-box: Primary vs Backup API
  s.addShape(pres.ShapeType.roundRect, { x: 7.00, y: 1.54, w: 5.60, h: 1.48, fill: { color: C.bgAlt }, line: { color: C.m5, pt: 1 }, rectRadius: 0.06 });
  s.addText('Core REST Contract /api/v1 & Client Failover (REQ06–07)', { x: 7.12, y: 1.60, w: 5.36, h: 0.24, fontFace: FONT, fontSize: 10, bold: true, color: C.m5 });
  addBullets(s, 7.10, 1.88, 5.40, 1.08, [
    { lead: 'HTTP 202 = Queued Only', text: 'UI renders queued/applied/stale/unknown truthfully; int64 IDs serialized as decimal strings.', color: C.text },
    { lead: 'Automatic Failover (<=12 s p95)', text: 'Client polls primary every 3 s -> 3 failures switch to UI01 S3; return waits >=15 s healthy.', color: C.text },
    { lead: 'Independent UI01 Budget', text: 'S3 backup validates pre-paired logins offline; camera disabled until 2-client stress passes.', color: C.m4 },
  ], 9.1, 3);

  // Bottom 2x2 grid: 4 Complementary Interaction Modes (REQ10 / >85% Rubric Target)
  s.addText('FOUR COMPLEMENTARY INTERACTION MODES (>3 REQUIRED BY RUBRIC)', {
    x: 7.00, y: 3.16, w: 5.60, h: 0.24, fontFace: MONO, fontSize: 8.5, bold: true, color: C.m1,
  });
  const modes = [
    { t: '1. Web / Phone UI (M23/M26)', d: 'M14 capability-driven cards, room views & SSE events on A01/UI01 (M5).', col: C.m5 },
    { t: '2. Physical Panel P01 (M10)', d: 'Buttons, pot setpoint & local STOP via direct C6 radio links (M4).', col: C.m4 },
    { t: '3. IR & Keypad N12 (M24)', d: 'Nano #2 decodes IR + keypad intents; P01 enforces ACLs (M4).', col: C.m3 },
    { t: '4. Local Voice V01 Opt (M25)', d: 'Jetson local STT -> allowlisted /api/v1 intents + confirmation (M5).', col: C.m1 },
  ];
  modes.forEach((md, i) => {
    const mx = 7.00 + (i % 2) * 2.86;
    const my = 3.48 + Math.floor(i / 2) * 1.10;
    s.addShape(pres.ShapeType.roundRect, { x: mx, y: my, w: 2.74, h: 0.98, fill: { color: C.cardHi }, line: { color: md.col, pt: 1.1 }, rectRadius: 0.06 });
    s.addText(md.t, { x: mx + 0.10, y: my + 0.08, w: 2.54, h: 0.24, fontFace: FONT, fontSize: 9.2, bold: true, color: md.col });
    s.addText(md.d, { x: mx + 0.10, y: my + 0.34, w: 2.54, h: 0.56, fontFace: FONT, fontSize: 8.4, color: C.body });
  });

  // Camera & Time Note
  s.addShape(pres.ShapeType.roundRect, { x: 7.00, y: 5.72, w: 5.60, h: 0.98, fill: { color: C.bgAlt }, line: { color: C.border, pt: 1 }, rectRadius: 0.06 });
  addBullets(s, 7.12, 5.80, 5.36, 0.86, [
    { lead: 'Vision Isolation (M29/M30, REQ15)', text: 'USB OV Cam on A01 & CAM02/UI01 stay LAN-only; face recognition never bypasses ACLs or stalls control.', color: C.m5 },
  ], 9.2);

  s.addNotes(
    '3:20-3:55 [Member 3 -> Member 5]: On Rooms A and B, Member 3 enforces a strict priority ladder: hardware Stop outranks a 10-minute local manual lease, which outranks authenticated remote commands, which outranks our dual-dwell comfort FSM. Stale sensors immediately inhibit automatic actuation without locking manual controls, and we are porting our working Arduino PCA9685/DHT prototype into IDF in Week 9. On the host side, Member 5 and Member 4 deliver matching /api/v1 endpoints across UNO Q and the independent S3 backup, achieving <=12 s target failover and four complementary interaction modes: phone web UI, P01 physical panel, N12 IR/keypad, and optional Jetson voice.'
  );
}

// =========================================================================
// SLIDE 8 — FAULT TOLERANCE & DEGRADED BEHAVIOUR (3:55 – 4:15)
// =========================================================================
{
  const s = pres.addSlide();
  addHeader(s, 8, 10, 'Section 7  •  System Resilience', 'Fault Tolerance & Degraded Behaviour Matrix', '3:55 – 4:15', [
    { label: 'Whole-System Behaviour', color: C.m3 },
  ]);

  const cols = [
    { x: 0.55, w: 2.55, hdr: 'Injected Fault' },
    { x: 3.13, w: 2.35, hdr: 'Detecting Layer & Owner' },
    { x: 5.51, w: 4.55, hdr: 'Guaranteed System Response' },
    { x: 10.09, w: 2.69, hdr: 'Recovery & Invariant' },
  ];
  cols.forEach((c) => {
    s.addShape(pres.ShapeType.rect, { x: c.x, y: 1.08, w: c.w, h: 0.36, fill: { color: C.cardHi }, line: { color: C.border, pt: 1 } });
    s.addText(c.hdr, { x: c.x + 0.10, y: 1.09, w: c.w - 0.20, h: 0.34, fontFace: FONT, fontSize: 10, bold: true, color: C.text, valign: 'middle' });
  });

  const fRows = [
    ['UNO Q (A01) Powered Off', 'M23 Client / M22 UI01\n(Members 5 & 4)', '3x 3 s /health failures switch phone to UI01 S3 -> P01; offline paired logins still control rooms; leaves journal history.', 'M13 drains to SQLite when A01 returns (DB commit ACK only); A13/A14.', C.m5],
    ['Primary Bridge (G01) Off', 'M21 / M23 / M11\n(Members 1 & 5)', 'UI01+P01 backup serves phone requests cleanly; A01 marks field_path degraded and avoids false APPLIED outcomes.', 'Clients wait >=15 s healthy probes before switching back to A01.', C.m1],
    ['ESP-NOW Unavailable / Loss', 'M06 Router + M04 LoRa\n(Member 1)', '3 missed per-peer probes switch traffic seamlessly to 433 MHz LoRa under persistent duty ledger; control beats history.', 'M12 deduplicates same CommandId across radios; stable primary return.', C.m1],
    ['Both Radios / Router Down', 'M11 Zone / M13 Journal\n(Members 3 & 2)', 'Rooms Z01/Z02 & S01/H01 continue <=100 ms local stop, manual leases & comfort rules; M13 logs >=256 events + >=360 telem.', 'Outage tail recovers on restore; no old actuation queued or replayed (A03).', C.m3],
    ['Sensor or Nano N11/N12 Lost', 'M09 / M17 / M14\n(Members 3, 4 & 2)', 'Parent marks provider offline via M14 providerHealth() while staying reachable; Z01/Z02 mark readings STALE & inhibit auto move.', 'Manual stop & bounded manual panel controls stay 100% responsive (A18).', C.m4],
    ['Power Cut Mid-Write / Flash Fault', 'M13 Journal + BootId\n(Member 2)', 'Torn entries lacking CRC32C or trailing 0xC0FFEE5A are discarded cleanly; dual-slot BootId increments monotonically; actuators start INHIBITED.', 'Zero corrupt frames; stale commands rejected by BootId; <=5 s tail disclosed.', C.m2],
  ];

  fRows.forEach((fr, idx) => {
    const ry = 1.48 + idx * 0.86;
    const rh = 0.80;
    const bg = idx % 2 === 0 ? C.card : C.cardHi;
    s.addShape(pres.ShapeType.rect, { x: 0.55, y: ry, w: 0.07, h: rh, fill: { color: fr[4] }, line: { type: 'none' } });
    cols.forEach((c, ci) => {
      s.addShape(pres.ShapeType.rect, { x: c.x + (ci === 0 ? 0.07 : 0), y: ry, w: c.w - (ci === 0 ? 0.07 : 0), h: rh, fill: { color: bg }, line: { color: C.border, pt: 0.7 } });
      s.addText(fr[ci], { x: c.x + 0.10, y: ry + 0.04, w: c.w - 0.18, h: rh - 0.08, fontFace: FONT, fontSize: ci === 0 ? 9.5 : 8.7, bold: ci === 0, color: ci === 0 ? fr[4] : C.body, valign: 'middle' });
    });
  });

  s.addShape(pres.ShapeType.roundRect, { x: 0.55, y: 6.66, w: 12.23, h: 0.30, fill: { color: C.bgAlt }, line: { color: C.border, pt: 0.8 }, rectRadius: 0.05 });
  s.addText('Rubric Alignment (40% Demo/Viva >85% Band): Proves reliable degraded operation under controlled & challenging fault injections without single-point cascade.', {
    x: 0.65, y: 6.67, w: 12.03, h: 0.28, fontFace: FONT, fontSize: 9, color: C.muted, align: 'center', valign: 'middle',
  });

  s.addNotes(
    '3:55-4:15 [Member 3]: Every single failure mode in the specification degrades gracefully. If UNO Q or G01 drops offline, paired clients fail over to UI01 and P01 while edge nodes continue autonomously and log to flash. If ESP-NOW fails, COMMS shifts to LoRa without changing application framing or causing duplicate execution. If sensors, Nanos, or even both radios vanish, local safety switches remain active, and a mid-write power cut cleanly drops partial records without ever replaying old actuator motion on reboot.'
  );
}

// =========================================================================
// SLIDE 9 — CDR VERIFICATION EVIDENCE: EXECUTED vs NOT_RUN (4:15 – 4:35)
// =========================================================================
{
  const s = pres.addSlide();
  addHeader(s, 9, 10, 'Section 8  •  Verification Status & Honest Scope', 'CDR Evidence Scorecard: Executed vs Pending Lab Hardware', '4:15 – 4:35', [
    { label: 'M2 Host Verified', color: C.m2 },
    { label: 'Lab HW NOT_RUN', color: C.m3 },
  ]);

  // Left: EXECUTED & PASS
  addCard(s, 0.55, 1.06, 6.20, 5.84, 'EXECUTED & PASS (Host C++17 & Node OpenSSL)', C.m2, C.card);

  const passed = [
    ['verify_vectors.mjs', '29 / 29 PASS', 'Node v26.13 OpenSSL: M05 3-flight handshake, AES-GCM, 0x91..0x93 & negative vectors'],
    ['verify_all_contracts.mjs', '116 / 116 PASS', 'Static check: N01 <=200 lines, pins=null, zero exceptions/RTTI/heap STL, M27 manifest'],
    ['test_crypto_backend.cpp', 'PASS', 'Zig 0.13 C++17 (-fno-exceptions -fno-rtti) + Windows CNG BCrypt & RFC 5869 HKDF'],
    ['test_m05_security.cpp', '250 / 250 PASS', 'Golden vectors, wrong PSK, 64-bit replay edge, reboot, rate limit + COMMS failover'],
    ['test_m12_commands.cpp', '164 / 164 PASS', '50B/46B codecs, auth-before-cache, A01+UI01 cross-backend dedupe, 64/60s cache'],
    ['test_m13_journal.cpp', '5,456 / 5,456 PASS', '73-byte-phase power cuts, CRC corruption, 256 evts + >=360 telem wrap, DB-only ACK'],
    ['test_m14_discovery.cpp', '54 / 54 PASS', '2048B UTF-8 JSON, XSS/ACL block, 19-frag pool=2, unknown=read-only, providerHealth'],
    ['N01 main.cpp (-c)', 'EXIT 0 (0 warn)', 'ESP32-C6 N01 composition root compiles cleanly with COMMS + all Member 2 libs'],
  ];
  passed.forEach((p, i) => {
    const py = 1.54 + i * 0.65;
    s.addShape(pres.ShapeType.roundRect, { x: 0.72, y: py, w: 5.86, h: 0.57, fill: { color: C.bgAlt }, line: { color: C.border, pt: 0.8 }, rectRadius: 0.05 });
    s.addShape(pres.ShapeType.roundRect, { x: 4.92, y: py + 0.08, w: 1.56, h: 0.24, fill: { color: C.okBg }, line: { color: C.m2, pt: 0.8 }, rectRadius: 0.04 });
    s.addText(p[1], { x: 4.92, y: py + 0.08, w: 1.56, h: 0.24, fontFace: MONO, fontSize: 8.2, bold: true, color: C.m2, align: 'center', valign: 'middle' });
    s.addText(p[0], { x: 0.84, y: py + 0.05, w: 3.95, h: 0.22, fontFace: MONO, fontSize: 9.2, bold: true, color: C.text });
    s.addText(p[2], { x: 0.84, y: py + 0.29, w: 5.62, h: 0.24, fontFace: FONT, fontSize: 8.3, color: C.body });
  });

  // Right: NOT_RUN (Pending Lab Hardware & Toolchain)
  addCard(s, 6.95, 1.06, 5.83, 5.84, 'EXPLICITLY NOT_RUN (Scheduled Weeks 9–11)', C.m3, C.card);

  const notRun = [
    { h: 'ESP-IDF v5.2.3 Target Builds & Flash (A20)', d: 'Cross-compile G01/S01/H01/P01/R01/N01 (C6), Z01/Z02 (WROOM) & UI01/CAM02 (S3) on lab SDK; verify heap & MbedTlsCrypto.', col: C.m1 },
    { h: 'Physical Pin Continuity & Electrical Sign-Off (A15–A16)', d: 'Verify all 13 boards + servo 5 V rail droop on oscilloscope + Nano level shifting before setting verified=true.', col: C.m4 },
    { h: 'Live RF ESP-NOW / 433 MHz LoRa Trials (A02, A04)', d: 'Measure 100 command latency samples (<=500 ms p95), LoRa SX1278 airtime & range, and packet sniffer checks (A05/A06).', col: C.m1 },
    { h: 'Python Services & Provisioning CLI Execution (A10, A12)', d: 'Execute pytest test_vectors.py, provision.py over USB-serial & UNO Q M21 /api/v1 HTTP + SQLite DB tests.', col: C.m5 },
    { h: 'Whole-System Failover & 8-Hour Soak (A08, A13, A23, A25–26)', d: '20 A01->UI01 failover trials (<=12 s p95), 60-min SPI NOR power-cut run, S3 HTTPS+camera stress & 8-hr soak.', col: C.m2 },
  ];
  notRun.forEach((nr, i) => {
    const py = 1.56 + i * 0.90;
    s.addShape(pres.ShapeType.roundRect, { x: 7.12, y: py, w: 5.50, h: 0.80, fill: { color: C.warnBg }, line: { color: nr.col, pt: 1 }, rectRadius: 0.06 });
    s.addShape(pres.ShapeType.roundRect, { x: 11.48, y: py + 0.08, w: 1.04, h: 0.22, fill: { color: C.bg }, line: { color: C.m3, pt: 0.8 }, rectRadius: 0.04 });
    s.addText('NOT_RUN', { x: 11.48, y: py + 0.08, w: 1.04, h: 0.22, fontFace: MONO, fontSize: 7.8, bold: true, color: C.m3, align: 'center', valign: 'middle' });
    s.addText(nr.h, { x: 7.22, y: py + 0.07, w: 4.18, h: 0.24, fontFace: FONT, fontSize: 9.2, bold: true, color: C.text });
    s.addText(nr.d, { x: 7.22, y: py + 0.34, w: 5.28, h: 0.42, fontFace: FONT, fontSize: 8.3, color: C.body });
  });

  s.addShape(pres.ShapeType.roundRect, { x: 7.12, y: 6.16, w: 5.50, h: 0.56, fill: { color: C.cardHi }, line: { color: C.m2, pt: 1 }, rectRadius: 0.05 });
  s.addText('Honest Engineering Rule: Mock/host passes verify logic & codecs ONLY — physical electrical & RF acceptance claims start in Week 9 with raw logs & scope traces.', {
    x: 7.22, y: 6.19, w: 5.30, h: 0.50, fontFace: FONT, fontSize: 8.5, bold: true, color: C.m2, valign: 'middle',
  });

  s.addNotes(
    '4:15-4:35 [Member 2]: Per course engineering rules, we separate executed verification from unrun hardware tests. On host with Node OpenSSL and Zig C++17 (-fno-exceptions -fno-rtti), we pass 29 golden cryptographic vectors, 116 static contract checks, 250 M05+COMMS failover checks, 164 M12 command dedupe checks, 5,456 M13 flash power-cut and wrap checks, 54 M14 JSON validation checks, and a zero-warning N01 build. Everything requiring physical boards, ESP-IDF flashing, Python pytest, oscilloscope timing, on-air RF testing, and the 8-hour soak remains honestly marked NOT_RUN for Weeks 9 to 11.'
  );
}

// =========================================================================
// SLIDE 10 — OPEN FREEZE GATES, RISKS & WEEKS 9–12 PLAN (4:35 – 4:50)
// =========================================================================
{
  const s = pres.addSlide();
  addHeader(s, 10, 10, 'Section 9  •  Critical Risks & Integration Roadmap', 'Open Freeze Gates & Weeks 9–12 Delivery Plan', '4:35 – 4:50', [
    { label: 'Lead + All 5', color: C.m1 },
  ]);

  // Top half: 3 Explicit Technical Risks (Honest critical reflection -> 30% Report Rubric!)
  s.addText('TOP THREE UNRESOLVED HARDWARE / INTEGRATION GATES (ACTIVE RISKS AT CDR)', {
    x: 0.55, y: 1.02, w: 12.2, h: 0.24, fontFace: MONO, fontSize: 9, bold: true, color: C.m3,
  });

  const risks = [
    {
      t: 'Risk 1: UI01 S3 Camera/UART & P01 Pin HOLD',
      col: C.m4,
      body: 'UI01 S3 exact camera/PSRAM pin map is unidentified; P01 proposes 2 UARTs (UI01 + N12) + LoRa SPI on a compact C6.\nMitigation: Keep UI01 camera OFF; test free 3.3V UART pins first; drop N12 TX -> one-way RX if P01 UARTs conflict.',
    },
    {
      t: 'Risk 2: Arduino->IDF Port & Secret Hygiene',
      col: C.m3,
      body: 'Existing Member 3/Arduino prototype uses PCA9685 Arduino libs & arduino_secrets.h patterns.\nMitigation: Port Room A/B rules into IDF M07–11 in Wk 9; generate all PSKs/PMKs via M27 CSPRNG into untracked secrets_local/.',
    },
    {
      t: 'Risk 3: Servo Rail Droop & LoRa UK Duty Cycle',
      col: C.m1,
      body: 'Simultaneous 4x SG90 stalls can brown out shared 5 V/USB rails; 433 MHz LoRa SX1278 model/band & airtime must comply with UK IR-2030.\nMitigation: Bench-scope external fused 5 V rail before room linking; log airtime before enabling summaries.',
    },
  ];
  risks.forEach((rk, i) => {
    const rx = 0.55 + i * 4.18;
    addCard(s, rx, 1.30, 3.92, 2.15, rk.t, rk.col, C.card);
    s.addText(rk.body, { x: rx + 0.16, y: 1.76, w: 3.60, h: 1.60, fontFace: FONT, fontSize: 9.2, color: C.body, lineSpacingMultiple: 1.18 });
  });

  // Bottom half: Weeks 9–12 Execution Timeline (G0–G6 -> Wk 12 Showcase)
  s.addText('WEEKS 9–12 EXECUTION ROADMAP (GATES G0–G6  ->  FINAL SUBMISSION 15 DEC 2026)', {
    x: 0.55, y: 3.65, w: 12.2, h: 0.24, fontFace: MONO, fontSize: 9, bold: true, color: C.m1,
  });

  const weeks = [
    { wk: 'WEEK 9 (22 Nov)', gates: 'Gates G0–G2', col: C.m4, desc: '• Pin & rail audit on all 13 boards\n• IDF Z01 single-room local bench (A01)\n• Migrate Arduino -> M07–M11/M19\n• Run pytest + idf.py builds (A20–21)' },
    { wk: 'WEEK 10 (29 Nov)', gates: 'Gates G3–G4', col: C.m2, desc: '• G01<->Z01 ESP-NOW + LoRa failover\n• Bench flash power-cut trials (A08–09)\n• Provision M27 secrets + N01 onboarding\n• Verify A01 /api/v1 & SQLite commits' },
    { wk: 'WEEK 11 (6 Dec)', gates: 'Gates G5–G6', col: C.m5, desc: '• UI01 S3 + P01 independent failover (20 trials)\n• S3/USB camera stress tests (A25–26)\n• Phone + Panel + IR (+V01 opt) integration\n• 8-hr fleet soak + raw logs (A23)' },
    { wk: 'WEEK 12 (15 Dec)', gates: 'Showcase & Report', col: C.m1, desc: '• Live multi-platform lab demo (40%)\n• Fault-injection viva defence (all 5)\n• 16-page IEEE/MSc formal report (30%)\n• Assisted Work AI Declaration (A2,A6–9)' },
  ];
  weeks.forEach((wk, i) => {
    const wx = 0.55 + i * 3.12;
    addCard(s, wx, 3.96, 2.94, 2.75, `${wk.wk}  [${wk.gates}]`, wk.col, C.cardHi);
    s.addText(wk.desc, { x: wx + 0.14, y: 4.48, w: 2.66, h: 2.12, fontFace: FONT, fontSize: 9.2, color: C.body, lineSpacingMultiple: 1.25 });
    if (i < 3) {
      s.addText('>', { x: wx + 2.94, y: 5.10, w: 0.18, h: 0.40, fontFace: FONT, fontSize: 16, bold: true, color: C.muted, align: 'center' });
    }
  });

  s.addText('Questions?  —  Team ELEC520 (Members 1–5)  |  Repo: COMMS/ • components/{security,commands,journal,discovery} • targets/N01 • PINS/', {
    x: 0.55, y: 6.78, w: 12.23, h: 0.24, fontFace: FONT, fontSize: 9, bold: true, color: C.m1, align: 'center',
  });

  s.addNotes(
    '4:35-4:50 [Lead / Member 5]: Finally, three open hardware gates shape our next three weeks: confirming UI01 S3 UART pins without conflicting with camera/PSRAM and verifying P01s dual UART budget; migrating Member 3s working Arduino servo prototype into ESP-IDF with zero committed secrets; and scope-testing the external 5V servo rail alongside UK-compliant LoRa SX1278 airtime. Across Weeks 9 to 11 we execute Gates G0 through G6 in order: verified pins and Room A bench first, then dual-radio encryption, flash power-cuts, A01/UI01 failover, and the 8-hour soak ahead of our 15 December Showcase and 16-page report. Thank you — happy to take questions.'
  );
}

const outDir = path.join(ROOT, 'docs', 'cdr');
fs.mkdirSync(outDir, { recursive: true });
const outFile = path.join(outDir, 'ELEC520_CDR_Presentation.pptx');
await pres.writeFile({ fileName: outFile });
console.log(`Generated ${outFile} (${fs.statSync(outFile).size} bytes)`);

