# Instant UI — Minecraft Bedrock

Instant UI removes the built-in transition delay from Bedrock screens by overriding the global JSON-UI transition variables.

## What it changes

The resource pack sets these vanilla timing variables to zero:

- Screen push/pop and scale transitions
- Container open/close transitions

The result is that supported vanilla screens and server dialogs appear without the usual slide, fade, or scale-in animation. The pack changes UI timing only; it does not change item handling, gameplay, packets, or server rules.

## Important limit

A client resource pack cannot make a server send a container-open packet or a custom form sooner. Instant UI removes the local animation after the game receives the information. If the server itself takes a long time to answer, that network/server wait remains.

Custom resource packs or add-ons that use hard-coded animation durations instead of the global variables may keep their own animations.

## Install on Android / LeviLauncher

1. Download `InstantUI-Bedrock-1.26.66.mcpack` from the successful GitHub Actions build artifact.
2. Open the `.mcpack` with Minecraft / LeviLauncher to import it.
3. In Minecraft, open **Settings → Global Resources → My Packs** and activate **Instant UI**.
4. Put Instant UI above other resource packs that also change UI files, where the pack-order screen allows it.
5. Re-enter the world/server so the UI resources reload.

You do not need a behavior pack, scripts, experimental features, or a native `.so`.

## Build and test

Requires Python 3.10+ and only the Python standard library:

```bash
python -m unittest discover -s tests -v
python tools/build_pack.py
```

The output is written to `dist/InstantUI-Bedrock-1.26.66.mcpack`. The builder verifies the JSON, unique manifest UUIDs, expected transition variables, exact archive contents, and ZIP integrity.

## Compatibility

- Target: Minecraft Bedrock 1.26.66
- Minimum engine version in the manifest: 1.26.60
- Pack type: resource pack (`.mcpack`), compatible with the resource-pack system used by LeviLauncher

The resource pack's transition overrides are based on the vanilla global JSON-UI variables used by Bedrock. Device testing is still needed to confirm how the target server and any other active UI packs interact with resource-pack priority.
