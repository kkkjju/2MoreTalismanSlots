# 2 More Talisman Slots

This repository contains source and build instructions for review. It does not contain playable downloads.

| Version | Review materials |
| --- | --- |
| [RC2.1](RC2.1/README.md) | Offline setup for Instant and Quest, updated weight plugin, [candidate checksums](RC2.1/SHA256.txt) |
| [RC1](https://github.com/kkkjju/2MoreTalismanSlots/tree/92b70a3040452a4c60f4561c99bb514f92080548) | Original Nexus files 54573 and 54574. Use this pinned revision for the original submission. |

RC2.1의 설치 도구와 중량 모듈은 [RC2.1](RC2.1/) 폴더에서 확인하실 수 있습니다. 기존 RC1 검토 자료는 아래에 그대로 보관했습니다.

---

# 2 More Talisman Slots · 1.0.0 RC1

Source for manual review of the [ELDEN RING mod](https://www.nexusmods.com/eldenring/mods/12020?tab=files), Instant (54573) and Quest (54574). Use this tree to inspect and build the software. No game launch or game installation is required to compile it.

## What the binaries do

- **Instant** and **Quest** contain the respective release ZIP's Source directory. Prepare.exe is the .NET Windows host for Prepare.dll. The utility validates local inputs, reads the player's game data using local Smithbox and game libraries, applies the edition's embedded Changes.json, and assembles a Ready folder next to the utility. The original release's Files folder and readme.txt are needed to run preparation. The input manifest checks hashes, so substituting a different build can fail validation.
- **Equip** contains the C++ sources for ER6SlotEquipMode.dll. ME3 loads it in the offline game process. It hooks game functions for equipment selection, UI, extra slots and effects. It reads local save information to identify the character and stores additional slot state separately.
- **Weight** contains the C++ source for ER6SlotWeightTrace.dll. It looks up the equipment plugin's supplemental mass export and hooks equipment load accounting when available. Both plugins use in-process memory protection changes for hooks and can write local diagnostic logs.
- Both editions ship the same native plugins. Release-SHA256.txt identifies the two local release archives and all compiled files within each.

## Build the preparation utility

Use Windows x64, the .NET SDK with .NET 10 Windows Desktop targeting packs, and [Smithbox 3.0.0](https://github.com/vawser/Smithbox/releases). Keep the Smithbox Libs directory intact. In a Windows command prompt at this repository's root, change the example path to the extracted Smithbox directory.

~~~bat
set "SMITHBOX=D:\Tools\Smithbox-3.0.0"
dotnet build Instant\Prepare.csproj --no-incremental --disable-build-servers -c Release -p:Smithbox="%SMITHBOX%" -o out\Instant
dotnet build Quest\Prepare.csproj --no-incremental --disable-build-servers -c Release -p:Smithbox="%SMITHBOX%" -o out\Quest
~~~

Each output directory contains Prepare.exe, Prepare.dll, Prepare.deps.json and Prepare.runtimeconfig.json. The projects embed different manifests. See each edition's Build.txt and COPYING.txt for the preparation utility's GPL-3.0-or-later terms. These terms do not extend to the native plugins, game data or third-party software.

## Build the native plugins

Open an x64 Native Tools Command Prompt for Visual Studio with MSVC C++20 and the Windows SDK. From the repository root, use an empty output folder. Run each compiler command as one line.

~~~bat
mkdir out\Native
pushd out\Native
cl.exe /nologo /std:c++20 /W4 /WX /utf-8 /EHsc /O2 /MT /Fe:ER6SlotEquipTrace.dll /LD ..\..\Equip\trace\equipment_trace.cpp ..\..\Equip\core\slots.cpp ..\..\Equip\core\equipment-cursor.cpp ..\..\Equip\core\native-inventory.cpp ..\..\Equip\core\native-effect-controller.cpp ..\..\Equip\core\save-identity.cpp /link xinput.lib user32.lib
cl.exe /nologo /std:c++20 /W4 /WX /utf-8 /EHsc /O2 /MT /Fe:ER6SlotWeightTrace.dll /LD ..\..\Weight\trace\weight_trace.cpp /link xinput.lib user32.lib
popd
~~~

The RC1 release packages the first build output, ER6SlotEquipTrace.dll, under the name ER6SlotEquipMode.dll. The second retains its build name. One known issue under investigation is that the weight plugin still looks for the first DLL by its build name. If that lookup fails, supplemental weight accounting is disabled. The review sources retain the RC1 behavior.

## Verification scope

Local rebuilds with .NET SDK 11.0.101 targeting net10.0-windows matched all four preparation outputs in each ZIP byte for byte. The native DLLs in each ZIP matched the retained original build outputs. Their PE headers identify linker 14.43. Both C++ projects compiled with MSVC 14.52.37025 and Windows SDK 10.0.26100.0, but the rebuilt binaries differed in size and code sections from RC1. Exact native reproducibility has not been established. These comparisons are build checks only. No security certification or in-game verification is implied.

OpenAI Codex assisted with development, testing and documentation.
