# 2 More Talisman Slots · 1.0.0 RC2.1 · review candidate

These sources correspond to the Windows x64 Instant and Quest RC2.1 candidates listed in [SHA256.txt](SHA256.txt). The hashes identify local packages prepared for review. They do not imply publication or security approval. For Nexus files 54573 and 54574, see the [original RC1 revision](https://github.com/kkkjju/2MoreTalismanSlots/tree/92b70a3040452a4c60f4561c99bb514f92080548).

## Changes since RC1

- Setup now bundles its runtime and reads the player's installed game data locally. Players do not need a separate Smithbox installation.
- The weight plugin now looks for ER6SlotEquipMode.dll when reading the fifth and sixth slots. The equipment plugin itself is unchanged.
- [Instant](Instant/Source) unlocks all six slots immediately. [Quest](Quest/Source) adds two pouches to DLC progression. Use only one edition at a time.
- Installation and profile checks do not establish in-game behavior. Equip load, roll thresholds, cancellation in empty slots, persistence and quest progression still need in-game verification.

## Setup

The two Source folders match the corresponding RC2.1 ZIPs. Setup reads local Steam paths or a chosen game folder, checks input hashes, applies local changes in a new staging directory, verifies results and creates Ready. It does not install system components, send data over the network, start the game, or change saves. Microsoft’s self-contained runtime may extract its native libraries under the user's temporary folder.

1. Use the .NET SDK with Windows desktop build support. Tested with 11.0.101 targeting net10.0-windows, runtime 10.0.16 for win-x64.
2. For each edition, keep its Libraries/EldenRingDictionary.txt, a small list of paths used by the edition. Get the [official Smithbox 3.0.0 release ZIP](https://github.com/vawser/Smithbox/releases/tag/3.0.0). From Libs, copy the 13 individual DLLs named in SHA256.txt to that edition’s Libraries folder. Verify their hashes. No game DLLs are required to build the tool.
3. From Instant/Source or Quest/Source run the following command. See Build.txt and COPYING.txt in the same folder.

~~~console
dotnet publish Setup.csproj -c Release -o build
~~~

The two Setup.exe outputs embed different Changes.json files. Each tool needs the matching Files folder and readme.txt from the matching RC2.1 archive for setup. Changes include literal patch data and input/output hashes. The source tree omits executables, DLLs, complete game resources and Ready directories.

## Other components

- [RC1 equipment plugin source and build instructions](https://github.com/kkkjju/2MoreTalismanSlots/tree/92b70a3040452a4c60f4561c99bb514f92080548#build-the-native-plugins). ER6SlotEquipMode.dll remains unchanged. The RC1 reproducibility notes apply.
- The rebuilt ER6SlotWeightTrace.dll looks up the deployed ER6SlotEquipMode.dll for slot 5/6 weights. This resolves the provider name mismatch in RC1. Use the Weight/trace/weight_trace.cpp in this snapshot. From a Visual Studio x64 Native Tools prompt in a new out/Native directory under this snapshot, run

~~~console
cl.exe /nologo /std:c++20 /W4 /WX /utf-8 /EHsc /O2 /MT /Fe:ER6SlotWeightTrace.dll /LD ..\..\Weight\trace\weight_trace.cpp /link xinput.lib user32.lib
~~~

Compiler and linker versions and timestamps may affect the binary hash.


- [Smithbox / Andre complete source at the pinned revision](https://github.com/vawser/Smithbox/archive/9a20a59f5d363b84393fd1553ed5bc698a7ede13.zip). See Notices/Components, including Smithbox-Native-Notices.txt, and Notices/ThirdParty for licenses and additional source locations.
- The setup tool is GPL-3.0-or-later. Separate terms apply to other components. OpenAI Codex assisted with code, tests and documentation.
