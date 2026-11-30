# A2Z PSP 0.6.0

A2Z PSP applies alphabetical or manual order to the Game menu on a PSP with
custom firmware. Alphabetical order uses the title stored in each game or app,
sorts numbers in sequence (Game 2 before Game 10), and uses the file or folder
name when it cannot read a title.

Developed by **Reto** at **RefurbedTech**. [GitHub repository](https://github.com/RT-Online/A2Z-PSP).

## Install

1. Unzip the download. To upgrade, replace the `EBOOT.PBP` inside your
   existing `MENUAZ` folder. For a new install, copy
   `PSP/GAME/MENUAZ` into the matching folder on the Memory Stick (`ms0:`) or
   PSP Go System Storage (`ef0:`).
2. If Game Categories Lite hides uncategorized apps, put the `MENUAZ` folder
   inside an existing visible category. For example,
   `ef0:/PSP/GAME/CAT_Utilities/MENUAZ/EBOOT.PBP`.
3. Disconnect USB and launch **A2Z PSP** from the Game menu.

## Group list controls

| Control | Action |
| --- | --- |
| **D-pad** | Up/Down highlights a group. Left/Right jumps a page. |
| **X** | Preview the highlighted group or **All groups**. |
| **Square** | Open **Manual** for a group with at least two titles. |
| **Triangle** | Manage the highlighted category or move titles from **Uncategorized**. |
| **Start** | Open the app menu. |
| **L/R** | Switch between available storage devices. |
| **Select** | Open the exit confirmation from any screen. |

**Circle** goes back or cancels. The **Start** menu contains **New group**,
**Rescan storage**, **Category folders**, and **About**. **Undo last sort** or
**Recover sort** appears when the active drive has a saved or interrupted sort.

## PSP Go storage

For both drives, install A2Z PSP on the Memory Stick and launch it from
**Game → Memory Stick**.

Launching from **Game → System Storage** can make the PSP use internal
storage for the `ms0:` path too. A2Z PSP then shows **Card redirected** and
lists System Storage. **L/R** opens card-access help. [ARK launch behavior](https://github.com/PSP-Archive/ARK-4/blob/main/CHANGELOG.md#version-42065-2023-10-08)

On ARK, you can also launch the internal copy from **Custom Launcher** with
**Menu Settings → Redirect ms0 to ef0** set to **Off**. [ARK launcher settings](https://github.com/PSP-Arkfive/ARK-5/wiki/Custom-Launcher#menu-settings)

## Alphabetical order

1. Pick one group or **All groups**. Press **Cross** to preview the new order.
   Use the D-pad to scroll. Left and Right move a page at a time.
2. Press **Cross** again and confirm. Circle backs out of the preview or
   cancels the confirmation.
3. Press **Select**, then **X** to exit to the Game menu. If it still
   displays the cached order, use **Restart VSH** or restart the PSP.

## Manual order

1. Highlight a group with at least two titles and press **Square** for
   **Manual**. The shortcut also works from the group's preview.
2. Highlight a title and press **X** to pick it up. Move it with **Up/Down**
   and press **X** to place it. **Circle** cancels a move in progress.
3. Press **Square** and confirm with **X** to save. **Select** opens the
   exit confirmation. Press **X** to exit or **Circle** to cancel.
   The popup flags any unsaved manual changes.

If a sort was interrupted, use **Start → Recover sort** to restore the saved
timestamps before you apply another sort.

## Game Categories Lite

The app scans the top level and one category level under `PSP/GAME` and
`ISO`. It sorts within each category, including matching category names
across both folders, and sorts uncategorized entries as a group. It leaves
category folder names, category order, and plugin settings as they are.

Use **Start → Category folders** to choose which folder names qualify as
groups in A2Z PSP. **Auto** follows the saved Game Categories Lite prefix
setting when available. **CAT_ folders** recognizes the `CAT_` prefix and
**Any folders** also recognizes plain folder names. The preview can include
entries the XMB hides through its plugin filters or uncategorized setting.

### Manage groups and move titles

1. With Categories Lite detected, choose **Start → New group** from the
   group list. Use the D-pad and **X** to type the group's name,
   then press **Start** to preview the folder name and **X** to create it.
2. Highlight a category and press **Triangle** for **Manage group**.
   The shortcut also works from the category's preview.
   Choose **Rename group** to edit its name. The category keeps its number
   and A2Z PSP renames its matching folders in both locations.
   Choose **Delete empty group** to remove it after moving its titles out.
   Both folders must be empty, including any extra files or subfolders.
3. Choose **Move titles** under **Manage group**. From **Uncategorized**,
   pressing **Triangle** opens the move picker directly. Mark titles with
   **X**, press **Square** to list destinations, then press **X** to choose
   a group and again to confirm. Titles can also move back to **Uncategorized**.
4. Exit to the Game menu. Choose **Restart VSH** if the menu still shows the
   old group list. Empty groups appear in A2Z PSP and show up in the Game
   menu after they contain a title.

A2Z PSP follows the plugin's folder naming setting. When categories are
numbered, it checks both `PSP/GAME` and `ISO` on the chosen drive and assigns
an unused number from 00 through 99. A single group uses the same folder
name in both locations. PSP disc images move within `ISO`, and homebrew and
PS1 apps move as whole folders within `PSP/GAME`. An existing destination file
or folder with the same name blocks the move.
In Categories Lite's Folders mode, the eight-group and combined folder-name
limits apply when adding titles.

## File formats and timestamps

- Homebrew and PS1 entries installed as PBP folders, plus PSP disc images
  in ISO, CSO (including v2), ZSO, DAX, and JSO formats. A disc image must
  already be supported by your custom firmware for it to appear in the XMB.
  LZO-compressed JSO images use their file names for sorting.
- The app updates the creation and modification timestamps of game folders
  and disc image files. It keeps file contents, paths, and saves intact.
  The undo data is saved under `PSP/MENUAZ` on the storage device being sorted.
- The preview font covers Latin, Greek, and Cyrillic text. Other characters
  can appear as question marks in the app. It still uses their encoded
  titles to determine the order.
- PPSSPP can run the app and preview a catalog. Moving titles requires
  support for the PSP FAT move command, which is absent in PPSSPP 1.20.4.
  Use a PSP to apply timestamp changes and verify the Game menu.

## Build from source

Run `make` from the repository root or the release ZIP's `source` directory
with the PSPDEV toolchain on your `PATH`. PSPDEV's zlib and LZ4 packages are
linked into the EBOOT.
The generated font and icon are included. To regenerate them, run
`python3 tools/make_art.py` with Pillow and DejaVu Sans installed. See
`assets/DejaVu-LICENSE.txt` for the font license.
