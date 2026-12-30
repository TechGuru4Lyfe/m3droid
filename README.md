# m3droid

Runs **Android m3-rc20** (11 November 2007, the first Android released to the public) inside an ordinary Android app.
No root, no flashing.

- Own ARM926EJ-S interpreter and "Goldfish" board (display, touch, keys, NAND, SD card, sound, GSM modem, Ethernet + NAT), plain C, no dependencies.
- The guest screen fills the phone, or sits in one of the original 2007 emulator bodies (Sooner, red touch phone).
- m3's browser sends everything to a T-Mobile WAP proxy that no longer exists. The app takes that address over, fetches pages with modern HTTPS and simplifies them (`Gateway.java`).
- Calls are simulated.

## System files
Not included. The app downloads `android_sdk_windows_m3-rc20a.zip` once from `dl.google.com` and checks its SHA-256.
Google's SDK license applies to those files; do not redistribute them with the app.

## Build
Needs Android SDK 36, NDK 28.2.13676358, CMake 3.22.1 and JDK 17+. Set `sdk.dir` in `local.properties`, then:

    ./gradlew assembleRelease

Without a key of your own the build is signed with the debug key, which is only for testing.

## Release
Run `./setup-release.sh` once to create a signing key and store it in the repository's secrets. Then push a tag such as `v1.0`: GitHub Actions builds the signed APK and puts it in a draft release.

The code was written with Claude (AI).

## Known limits
- Google services from 2007 (Maps tiles, sign-in, chat) are offline for good.
- `https://` typed inside m3 does not work; type `http://` and the gateway upgrades it.
- Between the gateway and m3 pages are plain text inside the app. Do not type important passwords in m3's browser.
- m3 has no SMS app.
