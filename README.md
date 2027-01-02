<div align="center">

# iOS 16 on a Redmi Note 7

**A real iOS 16, running on a Xiaomi phone that was made for Android.**

![iOS](https://img.shields.io/badge/iOS-16.7.16-0A84FF?style=flat-square&logo=apple&logoColor=white)
![Device](https://img.shields.io/badge/Redmi_Note_7-lavender-FF6900?style=flat-square&logo=xiaomi&logoColor=white)
![Status](https://img.shields.io/badge/status-experimental-FFB300?style=flat-square)

English · [Español](README.es.md)

<img src="docs/images/home-screen.jpg" width="240" alt="iOS 16 home screen on the Redmi Note 7">
&nbsp;
<img src="docs/images/settings.jpg" width="240" alt="The Settings app">
&nbsp;
<img src="docs/images/siri-setup.jpg" width="240" alt="The Siri setup screen">

</div>

## What is this?

iOS only runs on Apple's phones. This project makes it start on a **Redmi Note 7**, a 2019 Android phone.

It is not a theme or a launcher that imitates an iPhone. It is Apple's own system running directly on the phone. For that
we adapt the *kernel* (the heart of the system, which Apple publishes as open source) and write the parts that
let iOS use the Xiaomi's screen, touch panel, speaker and the rest of its hardware.

It is a hobby and research project. **It is not ready to be your everyday phone.**

## What already works

| | | |
| :-: | --- | --- |
| ✅ | **It boots** | Reaches the lock screen and the home screen, and opens Settings |
| ✅ | **Touch** | Taps and swipes |
| ✅ | **Side buttons** | Power and volume |
| ✅ | **Graphics chip (GPU)** | iOS can already draw with it, but still slowly |
| ✅ | **Sound** | Ringtones and alerts play on the speaker |
| ✅ | **Microphone** | An app can record and play it back (checked with Voice Memos). Calls not possible yet. Needs the audio plug-in on the phone ([docs/AUDIO.md](docs/AUDIO.md)) |
| ✅ | **Screen brightness** | With the usual iOS slider |
| ✅ | **Battery level** | iOS gets the real charge of the battery |
| ✅ | **Flash / torch LED** | Kernel control verified on the phone (not wired to iOS Control Center yet) |
| ✅ | **Vibration** | iOS feedback vibrations feel like an iPhone X (checked with a test app), keyboard haptics work; unlocking does not vibrate, same as the iPhone X. Calls and alerts not tried. Needs the audio plug-in on the phone ([docs/HAPTICS.md](docs/HAPTICS.md)) |
| ✅ | **USB connection** | To control the phone from a computer |

## What is missing

| | | |
| :-: | --- | --- |
| 🚧 | **Internet (Wi-Fi)** | In progress |
| 🚧 | **Smooth graphics** | In progress |
| 🚧 | **Front and rear cameras** | In progress |
| 🚧 | **Bluetooth** | Experimental: a speaker connects and plays, the sound is choppy. [How to set it up](docs/BLUETOOTH.md) |
| ❌ | **SIM card** | No calls, messages or mobile data |
| ❌ | **Headphones** | Not done |
| ❌ | **Anything that needs an Apple sign-in** | iMessage, FaceTime and the App Store **do not work**, nor other things that need to authenticate with Apple |
| ❌ | **Gyroscope** | Does not work yet |
| ⚠️ | **System glitches** | Some widgets stay empty and some apps or services close by themselves |

## Where we are now

We are working on two main things:

**1. Wi-Fi**, so that the phone has internet.

**2. Reaching 30 frames per second.** The more frames per second (FPS), the smoother the animations look:

| How the screen is drawn | Today | Goal |
| --- | :-: | :-: |
| With the processor (CPU) | about 20 FPS | – |
| With the graphics chip (GPU) | about 10 FPS | **30 FPS** |

Yes, today the GPU is slower than the processor. It has only just started to work with iOS and is far from tuned; once
it is, it should be the faster of the two and leave the processor free for the apps.

## Can I try it?

Only if you have a Redmi Note 7 with an unlocked bootloader, know your way around flashing phones, and accept that
**everything stored on it will be erased**. There is no ready-made download: Apple's files are not included, and each person
has to get them on their own.

- [Quick start](docs/QUICKSTART.md): how to build the current version
- [Installing and starting it](docs/BOOT.md)
- [Going back to Android](docs/RESTORE.md)

Please do not use it with your Apple ID or your personal data.

## Want to know more?

| | |
| --- | --- |
| [Technical overview](docs/TECHNICAL.md) | How everything works inside, with measurements |
| [Achievements](docs/ACHIEVEMENTS.md) | What was achieved, and when |
| [Roadmap](docs/ROADMAP.md) | What comes next |
| [Problems and solutions](docs/TROUBLESHOOTING.md) | When something fails |
| [lavender-metal](https://github.com/pcorezzola/lavender-metal) | The GPU part, in its own repository |

Do you have a Redmi Note 7 and want to help? Open an *issue* and tell us what you tried.

## Thanks

This project stands on the work of others: [ios-lavender](https://github.com/aLpHa-Git-69/ios-lavender),
[ios-sweet](https://github.com/dipa-studio/ios-sweet), [bergamota](https://github.com/ry-diffusion/bergamota),
[ios-topaz](https://github.com/MakrSas/ios-topaz) and [HackiOS](https://github.com/oosexgang/hakios-xnu-kernel).
The details are in [NOTICE.md](NOTICE.md).

## Legal

A non-commercial research project, not affiliated with Apple or Xiaomi. This repository contains no iOS files from Apple.
See [docs/LEGAL.md](docs/LEGAL.md).
