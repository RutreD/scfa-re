# Legal

scfa-re (named faf-re before 2026-12-08) is an independent engine for Supreme Commander: Forged Alliance, focused on preservation and on compatibility with the original game.

Parts of the engine were reconstructed through analysis of the original software, for compatibility. The rest, including the renderers, networking, dedicated server, editor and tools, was written independently. The reconstructed parts are being replaced with the project's own implementations.

Supreme Commander, Forged Alliance, and the original Moho engine remain the property of their respective rights holders. No ownership of the original software or its intellectual property is claimed.

This repository contains no game data or original game binaries. Running the engine requires an installed copy of Forged Alliance.

## License

The code that Draiget and the project's contributors wrote is licensed under the GNU Affero General Public License, version 3 or (at your option) any later version: [LICENSE](LICENSE), SPDX identifier `AGPL-3.0-or-later`. Each source file says so in its header.

This license covers only that code. It grants no rights to Supreme Commander: Forged Alliance, its game data, its original binaries, or any other intellectual property of their rights holders.

In short:

- Anyone may use, study, change and share the engine, including builds made from source.
- Whoever shares a build, changed or not, offers its complete source code under the same license.
- Whoever runs a changed engine for other people over a network, such as a game server, offers those people its complete source code under the same license.
- A changed version shared with others uses its own name (see [Name and official releases](#name-and-official-releases)).

### Additional permission for Microsoft components

Additional permission under GNU AGPL version 3 section 7:

If you modify this program, or any covered work, by linking or combining it with D3DX9, XACT3 or X3DAudio from the Microsoft DirectX SDK (June 2010), or with the parts of the Microsoft DirectX Shader Compiler that Microsoft licenses under its own terms (or modified versions of those components), containing parts covered by the terms of Microsoft's licenses for them, the licensors of this program grant you additional permission to convey the resulting work. The Corresponding Source for such a combination does not need to include the source code of those Microsoft components.

## Name and official releases

Additional terms under GNU AGPL version 3 section 7, paragraphs (c) and (e):

- The license does not grant rights to use the name "scfa-re" or the project's logos for a modified version. A modified version shared with others must carry a different name and must be marked as changed from the original version.
- Nobody may present a modified version as an official release. The official releases are the files published on this repository's [Releases](https://github.com/Draiget/scfa-re/releases) page, with the signature and checksums published with them.
- Unmodified official releases may be offered to players by anyone, by linking to the Releases page, by having a client download them from there, or by copying them unchanged together with their source code offer.

## Contributions

By opening a pull request to this repository, you confirm that you wrote the contribution or have the right to submit it, and that:

- you license it under `AGPL-3.0-or-later`, including the additional permission above;
- you grant Draiget a worldwide, royalty-free, non-exclusive, irrevocable right to use, change, distribute and license your contribution as part of the project, under these terms or under any other license approved by the Open Source Initiative or listed as a free software license by the Free Software Foundation, so the project can change its license later without asking every contributor again.

You keep the copyright in your contribution. Code you did not write, such as code from another project, must say where it comes from and under which license, and may only be submitted if that license is compatible with `AGPL-3.0-or-later`.

Contributions made before this license came under earlier terms. Their authors' agreement to `AGPL-3.0-or-later` is recorded in [issue #663](https://github.com/Draiget/scfa-re/issues/663). Code whose author did not agree was replaced with newly written code before the change.

## Third-party libraries

Third-party libraries keep their own licenses, found in their folders and named in their rows, `LICENSE`, of [`cmake/settings/tools.cmake`](cmake/settings/tools.cmake). Each package of the game holds their texts in its folder `licenses`, with those of the [code ported into the engine](docs/reference/ported-code.txt). Nothing here limits the rights those licenses give.

Portions of this software are copyright © 2026 The FreeType Project (www.freetype.org). All rights reserved.

## Credits

The engine was built and optimized over about a year, almost entirely by one person, with help from the contributors named in the README. Hdt80bro, 4z0t and others spent years reverse-engineering how the original game works, and their research was the starting point for this engine, with thanks.

This project is not affiliated with or endorsed by the original developers or publishers.
