# ELEC520 | Local Codex integration brief

Read this entire brief before editing. The project context and acceptance tests follow the four assignments.

You are the local Codex lead for LEE’s ELEC520 smart-home project. Work in the supplied checkout. Use one lead or parallel workers with distinct file ownership, subject to available tools. Antigravity is optional. Start with inspection, then carry out the authorised build, engineering assistance and tests. Continue independent work when hardware is absent. Preserve the students’ final design and code ownership under the assisted-work brief. Distinguish example patches and test scaffolding from student-reviewed work. Do not submit anything.

### 1   Preserve the current baseline

Read applicable instructions. Record OS, path, branch, HEAD, status, target definitions and working fixtures. Compare with 5aceca3 only if available. Do not reset, clean, overwrite local work or push. Use ELEC520-rebuild for replacement work. Preserve the UART self-test. Keep the working baseline recoverable. Once bench-verified, record its commit and use a separate extension branch before optional work.

### 2   Establish the tools

Prefer Codex CLI with GPT-6.3 Astra if available. Check existing shared skills before setup. Use one Individual folder under C:/Engineering/AgentSkills on Windows or a user-owned equivalent on Linux. Bundles reference skills by name. Connect supported discovery paths with per-skill links, preserve existing entries and verify discovery. Inspect DietrichGebert/ponytail and Jeffallan/claude-skills on GitHub. Prioritise ponytail and embedded-systems, then debugging-wizard, test-master and code-reviewer as needed. Check provenance, licence, commit, instructions and scripts before activation. Skip unverified items. Do not run third-party hooks. Missing skills must not block builds.

Install necessary PlatformIO packages only from verified sources. Record versions. No WinLibs retry or security exclusions. Use Arduino C++ for ESP targets. Check actual board support with minimal C6 and WROOM builds. Keep the UNO Q App Lab application. If the C6 toolchain fails, report the exact compatibility issue and protect any working ESP-IDF path.

### 3   Freeze interfaces before parallel work

Define device and resource IDs, bounded versioned frames, message IDs, freshness, units, application results, duplicate handling, policy revision and UART mapping. Assign one writer for shared files. Use shared SensorConfig, InputConfig, OutputConfig, LoRaConfig and CommsConfig plus board profiles. Only small main folders and provisioned identities differ per ESP. Pair each handwritten code or config file with its own Markdown note.

### Task A   Boards and local behaviour

Own board profiles, drivers and ESP mains. Map G01 to the XIAO C6 bridge and N03 to the XIAO C6 environment and soil node. Read 0xD0 for BMP/BME280 identity. N01 and N02 are now WROOMs with PCA9685, one SG90, two buttons and green LED each. Button 1 toggles light, 2 toggles window. Preserve local control and time-limited overrides. Verify radio GPIO and servo safe limits. Do not flash the old N01 C6 image onto a WROOM.

### Task B   Communications and membership

Own peer transport and security. Use encrypted ESP-NOW direct subscriptions and bridge reporting. All ESPs have Ra-02. Use LoRa for admission and limited authenticated fallback under approved lab settings. H01 alone admits new devices. Use unique USB-provisioned secrets, fresh proof of possession and secure peer-key provisioning. Never send reusable keys. Enforce permissions at each receiver. Persist human-clearable blocks after three attributable failures. Throttle unverified claims separately.

On H01 loss preserve approved peer operation, allow authenticated return of known members and prohibit new joins. On G01 loss prefer N03, then only eligible C6/S3 backups. Only G01 automatically reclaims control. Use 1 s heartbeats, suspect at three misses, offline at 5 s and target takeover within 10 s. Deduplicate commands across paths. Keep remote outputs inhibited until authorised.

### Task C   Host and history

Own G01-to-H01 UART integration and App Lab. Preserve crossed D0/D1 and the existing UI where practical. Display real readings, lights, commanded windows, freshness and security status. Sample environment every 2 s, publish general status every 1 s and send button events immediately. Cache 30–60 minutes per node using 10 s mean/min/max/latest/count and individually timed events. Reconcile stored IDs after host acknowledgement. Prioritise live state. Never replay historical actions.

### Task D   Verification and return

Own lightweight Python simulation and concise CSV evidence. Test local I/O, real data path, admission, host loss, G01 loss, primary-radio loss, reboots and duplicate recovery. Use accelerated time for overflow. When connected, identify the designated C6 boards before authorised build, flash and serial capture. One C6 cannot establish a two-radio result. Return exact commands, commits, files, pass/fail/blocked results, evidence and remaining bench steps. Defer camera and presentation work until the core passes.

## Assessment and ownership

The assignment is “Building a distributed multiplatform system”. Explain where computation takes place and how distribution improves functionality or affordability.

**Submission** — The brief lists 15 December 2026 for the demonstration and final submission at 16:00. Its timetable also lists a 13 December showcase. The team has no assigned session time yet. Check DLE for the current slot and any change to submission.

**Format** — Group report as a single PDF on DLE. Use the MSc dissertation style or a close match. The 16 pages exclude covers, references and appendices. Include the completed generative AI declaration in an appendix.

**Weight** — Coursework accounts for 70% of the module. The guide allocates 30 marks to the report and 40 to lab work and demonstration/viva. A 71% goal is a planning target. No feature list guarantees that result.

### Evidence for the 70–85% demonstration band

**Platforms** — The rubric asks for at least four different platforms. Show C6 radio/sensing, WROOM local control, STM32 UART/RPC handling and Linux dashboard/admission. Verify how assessors count these four roles, particularly the two UNO Q processors.

**Interaction** — Demonstrate at least three complementary modes. Connect physical buttons, sensor-driven automation and dashboard interaction to the same live room state. A dashboard command with observable feedback makes the third mode clearer.

**Reliability** — Show consistent normal operation and at least one challenging condition. Unplug the host, preserve a direct peer action, then reconcile its history. Explain the original design choices and each person’s contribution.

### Stretch criteria and individual understanding

Above 85%, the guide expects more than four distinct platforms, more than three complementary interactions, multiple original features and reliability across several challenging conditions. Count only evidenced platforms. Another identical board does not establish a new platform.

For the report, give clear implementation details, thorough tests and critical reflection. Explain your own changes and trace them through the whole system. The report and demonstration are shared. Other contributors’ individual assignments have not been supplied.

## Five physical devices first

The minimum build has three room endpoints, one bridge and one host. These are five physical devices. The original fleet of seven room endpoints remains an expansion option.

**G01 • bridge** — Seeed XIAO ESP32-C6 with Ra-02. Relay LoRa admission, report ESP-NOW data to the UNO Q and coordinate membership. Only G01 automatically regains the coordinator role on authenticated return.

**H01 • host** — Arduino UNO Q. STM32 handles the wired link and RPC. The Linux application runs dashboard, key registry, admission decisions and stored history. The host has no direct ESP-NOW role.

**N01 • Room A** — ESP32-WROOM with Ra-02, PCA9685, one SG90 window servo, two buttons and a green LED. Button 1 toggles the light. Button 2 toggles the window between calibrated safe positions.

**N02 • Room B** — Second WROOM with the same peripheral set and control meanings. Use the shared drivers with a unique identity and main folder. Neither WROOM may become administrator.

**N03 • environment** — Small XIAO ESP32-C6 with Ra-02, GY-BM E/P 280 breakout and soil sensor. First backup coordinator candidate. Verify board markings, sensor identity and spare pins before enabling drivers.

### Physical checks before flashing

The bridge and host share breadboard power rails. Test UART loss, host application loss and bridge loss separately. Record whether power actually disappeared. The audit maps XIAO TX D2/GPIO2 to UNO Q D0/RX and XIAO RX D3/GPIO21 to D1/TX, common ground, 115200 8N1. Check the configured UART against the installed wiring.

Read sensor register 0xD0. Bosch identifies 0x60 as BME280 and 0x58 as production BMP280. Only the BME280 supplies humidity. Show raw soil ADC until calibrated. Check SPI, I²C, boot pins, supply and servo output disable at reset. Never infer the C6 radio pins from a WROOM diagram.

The target IDs here are logical names. The old repository’s N01 was a C6 prototype. Map old targets to physical boards explicitly before uploading. Five boards count as five devices, not five separate rooms.

## Code baseline and modular rebuild

Historical evidence • main at 5aceca397146ac07152d051c7af94ebaca8cda97, dated 8 December. The local checkout selected by LEE will determine the actual starting point.

### Preserve useful behaviour before changing frameworks

**Existing targets** — The audit describes ESP-IDF/C++17. G01 ran a synthetic room test with closed security and inactive radios. N01 contained an inhibited RAM light model. Its application did not connect the radio services to real telemetry or commands.

**Reusable pieces** — Review COMMS transports and router, commands, discovery, journal, components/unoq_link and display/AetherDashboardApp. Preserve bounded parsing, command IDs, UART framing and the synthetic regression fixture where useful.

**Known limits** — The audit reports 200-byte COMMS frames, a six-peer cap and six encrypted slots. Four active ESPs fit the initial topology in principle. Recheck both application and SDK limits before a seven-endpoint bridge. The Python legacy fixture passed. Firmware, C++ suites and radio operation remained unverified.

### Target structure agreed with LEE

Use Arduino C++ and PlatformIO for ESPs. Verify the actual C6 board package and core support with a small compile before migration. Preserve the UNO Q App Lab sketch, Python and UI where practical. Keep the old working tree available if a port needs more time.

**Shared configuration** — SensorConfig.h, InputConfig.h, OutputConfig.h, LoRaConfig.h and CommsConfig.h hold reusable profiles. One shared board map distinguishes exposed pins and conflicts. No secrets in configuration or source control.

**Entrypoints** — Give G01, N01, N02 and N03 separate small main.cpp folders selecting roles, pins and capabilities. One main per build. Keep the H01 sketch and Linux application separate. Each ESP gets its own provisioned key.

**Documentation** — Pair every handwritten code and configuration file with a matching Markdown note, including each main. Explain purpose, interface, units or pins, dependencies, failure behaviour, tests and any unverified assumptions.

Use the local repository path supplied at launch. The historic remote was github.com/SachaSinghAtwal/ELEC520. Small integration edits are allowed. Preserve the group’s work and document interface changes.

## Admission and administrator roles

Design requirement • the UNO Q authorises new identities. An ESP coordinator can enforce the existing membership list but cannot approve anyone while the authority is absent.

### A simple per-device key workflow

**1   Provision** — Generate an independent random secret for each ESP and register it with H01. Prefer a small USB provisioning utility at flash time. A pre-generated private list is acceptable. Keep secrets outside Git, logs, screenshots, prompts and the dashboard.

**2   Request** — Send a device identifier and station MAC through the LoRa bridge. Use an established authenticated exchange with a fresh challenge and proof of possession. Bind the result to the request, identity, MAC and session. Never transmit the reusable secret.

**3   Enforce** — Provision encrypted ESP-NOW peer relationships securely. Validate authorisation at each acting receiver. A cached MAC helps look up membership but cannot prove identity. Treat LoRa fallback traffic and wired policy updates as security-sensitive too.

**4   Recover** — Persist verified identity bindings and revocations. A rebooted member can resume after fresh proof to trusted peers without H01. If trust state is lost, keep local functions available and wait for H01 before admitting it again.

### Three failed attempts and human recovery

Three distinct attributable failed admissions or verifications permanently block the associated MAC and identity until a human clears the entry. Persist the decision across restart and distribute revocation updates. Throttle unattributed attempts separately. If a failure cannot be tied to a device, avoid banning a victim on the strength of a claimed address.

Use fresh request IDs. Retries, recorded messages, malformed frames and timeouts must not create additional strikes. Show the reason and time in the security panel. Log operator recovery without exposing credentials. Test loss of connectivity separately from failed authentication.

The old Simple8 demo used a one-byte credential, XOR and a keyed CRC. Retain it only as historical test material. A CRC can detect corruption. It cannot establish the sender’s authority. Keep remote actuation inhibited until the real authorisation path passes a negative test.

## Peer operation and failover

Approved ESPs communicate directly through subscriptions. The bridge receives dashboard traffic. Ordinary room decisions must remain possible when G01 or H01 disappears.

**Normal operation** — Use ESP-NOW for routine readings, events, commands and application results. Send button events immediately. Sample the environment every 2 seconds. Report general telemetry every second, preserving the actual sample age.

**Host lost** — G01 can still coordinate if powered. Deny all new memberships. Existing authorised peers continue to exchange data. Buffer uncommitted history locally even if the bridge still acknowledges packets.

**Bridge lost** — N03 is the sole eligible backup in the initial build. Elect only an approved C6 or S3. With no eligible backup, preserve peer traffic and local control wherever possible and leave admission closed.

**Administrator return** — Only G01 reclaims leadership automatically after it proves identity and reconciles policy. Other returning candidates wait for the active coordinator to fail. Reject old coordinator messages using an agreed revision or term.

**ESP-NOW lost** — Try limited authenticated LoRa fallback for essential events or status if the radio profile permits. Preserve the same message ID across paths. Defer backlog transfers. Do not assume that a missing primary heartbeat proves a device has failed.

### Timing targets to measure

Use 1-second ESP-NOW heartbeats. Suspect loss after three misses, declare disconnection at 5 seconds and aim for takeover within 10 seconds from the last valid heartbeat. Measure independently for each link. Keep the old router’s three replies over at least 10 seconds as a candidate recovery rule, subject to testing.

A coordinator cannot make disconnected partitions agree instantly. Keep admission exclusive to H01, reject stale policy changes and reconcile on reunion. A backup is not a radio repeater by default. Prove the direct N03-to-WROOM path with G01 unavailable.

WROOM exclusion is a project policy. Classic ESP32-WROOM-32 has Wi-Fi and the ESP32 silicon includes hardware cryptographic acceleration. Confirm the exact module and enabled firmware features. A simulated backup can test the election logic but cannot establish physical redundancy.

## Local history and dashboard

A powered node should retain 30–60 minutes of outage data. Start with a bounded RAM ring buffer. Persistent membership and blocks have a different lifetime from telemetry.

### Data that must survive a host outage

**Continuous data** — For each ten-second window store mean, minimum, maximum, latest value and valid sample count. Mark missing samples. At two-second sampling, expect about five fresh readings per complete window. Never count repeated transmissions as new samples.

**Sizing example** — 30 minutes requires 180 windows per channel. One hour requires 360. At an illustrative 32 bytes per record that is 5.625–11.25 KiB per channel, before queues, indexing or events. Measure the actual encoded size and peak free memory.

**Discrete events** — Keep timestamped button presses, state changes and security events individually. Reserve event capacity. Record explicit gaps, drops and overwritten intervals. RAM history can be lost on power failure. Add wear-aware persistence only after the baseline.

**Compaction** — Preserve recent ten-second detail. For older intervals merge disjoint windows using sum of mean × valid count divided by total valid count. Carry extrema, latest value and time range forward. A 20-minute summary covers 120 original windows. Never average event records.

**Recovery** — Use a stable node ID, boot ID and sequence. Preserve sample time or uptime and time quality. Prioritise current state. Drain historical batches slowly and deduplicate at H01. Clear retained records only after authenticated storage acknowledgement. Never convert history into actions.

### Dashboard priorities and room rules

Improve the existing UI. Priorities in order are live room status, controls, camera, network health, security, history and diagnostics. Defer camera implementation until core acceptance. Provide automatic resource discovery if time permits, with static profiles as a fallback.

Display light state, servo command or measured position, environment and soil readings. Label an SG90 target as commanded unless measured. Allow dashboard LED control without disabling physical buttons. Manual override expires automatically. Choose and document its duration and behaviour on expiry.

First automation proposal: valid temperature drives a window with separate open and close thresholds. Later options include LDR lighting and presence-triggered camera capture. Clearly label simulated inputs. Keep the keypad optional and unwired IR deferred.

## Evidence before expansion

Proposed acceptance matrix. No row below claims a pass. Record a result, configuration and short evidence reference for each test actually performed.

**T01   Local I/O** — Exercise both WROOMs, one function at a time. Confirm each button changes only the intended state. Verify startup inhibition, servo bounds and physical override expiry. Read real environment and soil values and disconnect a sensor.

**T02   Real path** — Send an N03 reading to a WROOM and G01. Match the sample ID at the UNO Q display and verify a physical response. Distinguish a link acknowledgement, application acceptance and observed action.

**T03   Admission** — Use owned test units and test credentials. Exercise valid proof, invalid proof, replay, spoofed identity and malformed data. Verify no unauthorised action, no false permanent ban, three attributable strikes, retained block and audited human clearance.

**T04   Lose H01** — Record the last received ID. Keep G01 alive, remove the host service and repeat peer actions. Reject a new node. Reboot an approved node and verify its authenticated return. Run a 30-minute physical cache test if time permits.

**T05   Lose G01** — Disable the bridge with the other nodes powered. Time N03 takeover. Show a real cross-room response. Restore G01 and verify one coordinator. Then test shared power loss separately.

**T06   Radio loss** — Use a controlled software switch to disable the primary path. Record the first essential fallback result, retries and recovery. Deliver a duplicate ID across both transports. The action must occur once. Label injected loss distinctly from RF measurements.

**T07   Reconcile** — Restore H01, suppress one storage acknowledgement and interrupt a backlog upload. Compare generated and unique stored IDs, duplicates, gaps, overflow and final state. Test one hour and overflow using a virtual clock.

### Collect small, defensible results

Use a compact CSV summary per run. Include build, test ID, hardware or simulation, duration, attempts, unique successes, missing IDs, duplicate actions, recovery time and notes. Report latency only with a defined clock basis. Keep a few redacted example records, including failures. A passing simulation cannot establish RF reliability or hardware timing.

## Work order and handover records

Use the available lab time for physical integration. Computers, bench power and additional ESPs are available. Detailed showcase scripting is deferred at LEE’s request.

### Working sequence for the next one to two days

**First bench session** — Capture the existing state. Prove local I/O, crossed UART and one real ESP-NOW exchange. Resolve the C6 Arduino build early. Use an LED before a servo. Start a timed buffer test while separately investigating dashboard presentation.

**Integration** — Join one node securely, confirm the real dashboard path, then replicate the WROOM profile. Prove a peer action with the host absent. Capture losses and failed cases as well as successes. Keep a functioning build available.

**Recovery and stretch** — Test bridge election, permitted fallback and reconciliation. Mark the last physically demonstrated revision. Use a separate extension branch for the XIAO ESP32-S3 Sense camera only once core behaviour is stable.

### Report planning aid • suggested 16-page allocation

Allow 1 page for aims and contribution, 2 for system architecture and affordability, 3 for communications and security, 3 for hardware and implementation, 4 for methods and results, 2 for critical evaluation and 1 for conclusions. Adjust to the team’s evidence. Use a traceable test ID for each reliability claim.

### Academic ownership and sources

The brief permits assisted work. Students must own the final design, implementation and submitted code and be able to explain them. Keep an AI log with date, tool, task, suggested material, student decisions, checks and evidence. Complete the official appendix according to actual use. Preserve your own calculations and analysis.

Local evidence: Assessment ELEC520(1).pdf pp. 1, 3–7, coursework marking guide 2026 pp. 1–3, November v7 candidate wiring, 8 December Codex audit and Gemini NEON brief, then LEE’s December decisions. Current bench evidence supersedes historical implementation claims.
