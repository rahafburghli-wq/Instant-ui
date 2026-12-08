# Instant UI + Bedrock Sodium

Two separate components for Minecraft Bedrock 1.26.66 on LeviLauncher Android:

- Instant UI — resource pack (.mcpack) that removes supported vanilla UI transition animations.
- Bedrock Sodium — native ARM64 LeviPack (.levipack) with an FPS/frame-time overlay and optional EGL/GLES rendering optimizations.

## Instant UI resource pack

Build locally with Python 3.10+:

```bash
python -m unittest discover -s tests -v
python tools/build_pack.py
```

GitHub Actions also builds InstantUI-Bedrock-1.26.66.mcpack on push.

## Bedrock Sodium native LeviPack

Source: native-mods/bedrock-sodium/

GitHub Actions builds bedrock-sodium-1.0.0-arm64-v8a.levipack using the pinned LeviLauncher Android preloader and Android NDK r28c. Import it from LeviLauncher's Mods page.

This is a Sodium-inspired native Bedrock optimizer, not Java Edition Sodium running on Bedrock. The experimental GL program-bind cache and VSync option are disabled by default; benchmark before enabling them. FPS gains are not guaranteed.

See the native mod README (native-mods/bedrock-sodium/README.md) for features, build details and installation.
