# N01 and N02 local I/O

The two active-low buttons use GPIO32 and GPIO33 and a 30 ms debounce. GPIO13 drives the local light. The second button updates the logical window target. The proposed PCA9685 bus uses GPIO21/22, address 0x40, channel 0 and GPIO16 for active-high OE. Fit the documented external OE pull-up and confirm the exact module supports GPIO16. Servo output defaults to disabled until measured endpoint counts are supplied. An I²C write failure raises OE and latches the driver disabled until reboot. Logs report commanded degrees and whether outputs are enabled. The serial output is a local bring-up diagnostic.

Reports carry LED state, commanded window angle, separate versions and owner uptime. Direct N03 temperature is accepted through the authorised room link. Signed dashboard light commands arrive through G01 and leave local buttons available. The owner records button, automatic window and LED command events for durable H01 reconciliation.
