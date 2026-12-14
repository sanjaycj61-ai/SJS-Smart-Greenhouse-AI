RELAY 1 ONLY: 4-channel relay board, Nano D6 -> IN1; relay VCC -> stable regulated 5V; relay GND -> Nano GND (shared with relay supply). Check any JD-VCC jumper against board markings. Leave IN2/IN3/IN4 unused.

5V DC PUMP: 5V pump supply + -> Relay 1 COM; Relay 1 NO -> pump +; pump - -> pump supply -. NC remains empty. Locate COM/NO via board underside marking or continuity meter, do not guess screw positions. Disconnect power when wiring. Relay coil power and pump power are distinct.

TRIGGER: configured active LOW (Nano D6 LOW energizes relay). Verify module type.
AUTO: confirmed dry 2 seconds starts pump, wet stops pump. 10-second safety timeout locks out until wet is detected (prevents flooding if moisture sensor never responds). MANUAL ON: 5-second test. OFF: immediate. At power-up OFF.

WARNING: Soil DO logic is configurable via existing webpage soil calibration; confirm dry/wet reading on dashboard before testing AUTO. Relay status is a command, not proof motor spins. Verify pump supply current. Use flyback diode across DC pump terminals (cathode on +), appropriately rated for pump current. Do not power motor from Nano.

Unchanged: camera clock 15 MHz, camera streaming, AI, other sensors, streetlight, Python server. Upload BOTH sketches.
