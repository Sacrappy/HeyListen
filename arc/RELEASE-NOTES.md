**HeyListen for Intel Arc, based on HeyListen v0.4.4.** Tested on an MSI Claw 8 AI+ (Arc 140V, driver 32.0.101.9261).

- Correct picture on Intel Arc integrated GPUs: no more white, half-drawn ground, sky and characters.
- 0% flicker with `RX_VK_MIRROR=1`.
- Intel XeSS 2 and AMD FSR 4 (community Vulkan build) as Upscaler choices.
- Longshot's community pipeline lists converted for HeyListen (~83,000 states) and pipeline libraries (`RX_VK_GPL=1`), against stutter in areas you have not visited yet (being tested).

**Files**
- `heylisten-arc-v0.4.4.patch`: apply in the v0.4.4 Builder's tools folder with `git apply -p2`, then build with `make_game.py --update <game folder> --fsr`. Steps are in the README.
- `hookshot_pipeline_states_shipped.bin.xz`: optional pipeline list for the game folder. The first start prepares it, which can take hours, once.

No game code, keys, firmware or generated files are included: you build the game from your own copy.

Contains code from HeyListen by Sacrappy (https://github.com/Sacrappy/HeyListen), licensed under the GNU GPL version 3 or later.
