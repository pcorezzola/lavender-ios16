# LavenderAudio.driver

The CoreAudio HAL plug-in (AudioServerPlugIn) that gives iOS a speaker: `mediaserverd` loads it, Apple's
`VirtualAudio.plugin` finds the devices by name (`Speaker`, `Hawking`, `Actuator`, `Codec`) and routes ringtones,
alerts and media to it, and the plug-in writes the mix to `/dev/lavender-audio` (patch `0584`).

- `build.sh` (on a Mac) builds it, `lavplay` and `lavrec`; `install.sh` puts it on a running phone and restarts `mediaserverd`.
- The install also moves `VirtualAudio.plugin` from `HAL.disabled` back to `/Library/Audio/Plug-Ins/HAL`. The root image
  has it disabled because `mediaserverd` crashes in it when there is no audio device.
- `lavplay 1007` plays an alert, `lavplay /Library/Ringtones/Apex.m4r 5` a ringtone. Log: `/var/tmp/lavaudio.log`.
- `lavrec 10` records 10 s with the iOS recorder and prints the levels (the recording is deleted). The microphone
  (`Codec`) comes from `/dev/lavender-mic` (patch `0585`, boot-arg `lavmic=1`); without it that input is silent.
- The kernel device appears about two to four minutes after boot; sounds before that are dropped.

Based on RedwoodAudio, part of HackiOS (MIT License, Copyright (c) 2026 OOSEX GANG), by way of the ios-topaz port.
The MIT License text is in `LICENSE.HackiOS`.
