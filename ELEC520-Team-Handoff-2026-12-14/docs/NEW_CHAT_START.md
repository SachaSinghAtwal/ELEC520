# Start a new ELEC520 chat

Copy the entire team handoff folder from the USB stick to a writable folder on the laptop. Open that local copy as the Codex workspace. Give the new chat the text below, or attach this file with a request to continue.

> Continue ELEC520 from this handoff. Read START_HERE.md, AGENTS.md, docs/PROJECT_STATUS.md, docs/tasks and docs/NODE_CODE_AND_CHANGES.md. Use docs/MASTER_CODE_AND_REPORT_GUIDE.md for design context and docs/testing/TEST_RESULTS.md for evidence. Check the actual connected boards and port identities before touching a board. Continue the highest-priority eligible task and update the task registers and evidence as you go. Preserve existing board provisioning, verify backups before flash, and get first-flash approval for newly connected hardware. Treat the supplied status and COM ports as historical until verified on this laptop.

## Laptop setup

- Use Python 3 to run `python -B -m unittest discover -s tests/protocol -v` from the copied project root. This check needs no physical hardware.
- Use PlatformIO and the pinned configuration in firmware/platformio.ini for production builds. On Windows, set a space-free build output path as explained in firmware/platformio.md. Allow network access to obtain the pinned build dependencies on a fresh machine.
- Install ESP-IDF 5.2.3 for a fresh build of the G01 legacy bench target. Use Arduino App Lab for H01. Its distinct Snapshot import ZIP is under output/dashboard.
- The compact offline bench images under output/bench-images are provided for recovery and continuity. See the README there and confirm the board and partition layout before writing. Source and archived images are available offline. A clean firmware build needs the appropriate toolchains.
- N01 used a CP2102 USB adapter. If Windows sees it without assigning a COM port, use the signed driver through Windows Update or the Silicon Labs CP210x VCP page. Identify devices by USB ID and serial number. Port numbers differ across computers.
- Obtain any needed commissioning credentials and verified original board backups through the project's private storage. Keep these out of the shared team handoff. Copying this folder does not copy the UNO Q live datastore.

## Resume the bench

N01 was last seen on COM6 running the isolated diagnostic. Its PCA9685 acknowledged at 0x40 with OE high. Physical button and LED checks, servo channel decisions, N02 bring-up, private production commissioning, the assessed rehearsal and RA-02 supply capture remain open. Read docs/PROJECT_STATUS.md for the exact list before proceeding.
