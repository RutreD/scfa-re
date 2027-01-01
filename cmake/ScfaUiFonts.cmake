# scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
# Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#
# The files of the interface's typeface, Exo 2 (cmake/ScfaDependencies.cmake), with its licence. cmake/ScfaUiArchive.cmake
# packs them into fonts/ of scfa-ui.nx2, and `scfa package` looks for them there.

# Engine addition: https://github.com/Draiget/scfa-re/issues/882

set(SCFA_UI_FONT_TEXT fonts/ttf/Exo2-SemiBold.ttf)
set(SCFA_UI_FONTS fonts/ttf/Exo2-Bold.ttf "${SCFA_UI_FONT_TEXT}" fonts/ttf/Exo2-SemiBoldItalic.ttf OFL.txt)
