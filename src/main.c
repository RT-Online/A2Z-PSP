#include "catalog.h"
#include "categories.h"
#include "order.h"
#include "screen.h"
#include "storage.h"

#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspkernel.h>
#include <psppower.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

PSP_MODULE_INFO("A2ZPSP", PSP_MODULE_USER, 0, 6);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(-1024);

#define PAGE_ROWS 6
#define KEY_COLUMNS 10
#define KEY_ROWS 4
#define BACKGROUND RGB(0x0e1728)
#define HEADER RGB(0x132139)
#define PANEL RGB(0x16253b)
#define SELECTED RGB(0x244254)
#define EDGE RGB(0x2d465d)
#define WHITE RGB(0xf2f7fd)
#define MUTED RGB(0xb9c9dc)
#define TEAL RGB(0x59e0c4)
#define AMBER RGB(0xffce87)
#define INK RGB(0x103137)

typedef enum {
    GROUPS, PREVIEW, MANUAL, OPTIONS, FOLDER_NAMES, ABOUT,
    MANAGE_GROUP, NAME_GROUP, PICK_TITLES, PICK_GROUP
} View;
typedef enum {
    CLOSED, APPLY, UNDO, RECOVER, DISCARD, EXIT, NOTICE,
    CREATE_GROUP, RENAME_GROUP, DELETE_GROUP, MOVE_TITLES
} Dialog;
typedef enum { GROUP_MOVE, GROUP_RENAME, GROUP_DELETE, GROUP_ACTION_COUNT } GroupAction;
typedef enum { OPTION_NEW_GROUP, OPTION_RESTORE, OPTION_RESCAN, OPTION_FOLDERS, OPTION_ABOUT, OPTION_COUNT } Option;

typedef struct {
    unsigned rows[MENU_LIMIT];
    unsigned saved[MENU_LIMIT];
    unsigned cursor;
    unsigned top;
    int picked;
} ManualOrder;

typedef struct {
    unsigned cursor;
    unsigned top;
} ListPosition;

static const char *const storage_names[] = { "Memory Stick", "System Storage" };
static const char keyboard_keys[] = "1234567890" "qwertyuiop" "asdfghjkl-" "zxcvbnm_ +";
static const char *const option_names[] = {
    "New group", "Undo last sort", "Rescan storage", "Category folders", "About"
};
static const struct {
    const char *name;
    const char *description;
} folder_names[] = {
    [PREFIX_AUTO] = { "Auto", "Use Categories Lite settings" },
    [PREFIX_CAT] = { "CAT_ folders", "Folder names starting with CAT_" },
    [PREFIX_ANY] = { "Any folders", "Both plain and CAT_ folder names" }
};
static Storage storage;
static StorageId drive;
static bool internal_launch;
static int redirection;
static Catalog catalog;
static PrefixMode prefix_mode;
static View view, group_back;
static Dialog dialog, dialog_before_exit;
static ManualOrder manual;
static GroupAction group_action;
static struct {
    Option rows[OPTION_COUNT];
    unsigned count;
    ListPosition position;
} options;
static ListPosition folder_position;
static char executable[MENU_PATH];
static struct {
    char text[CATEGORY_NAME_MAX + 1];
    unsigned length;
    unsigned key;
    bool uppercase;
    bool rename;
} keyboard;
static CategoryName new_category;
static struct {
    ListPosition titles;
    ListPosition group;
    bool selected[MENU_LIMIT];
    unsigned count;
} move;
static unsigned selection, preview_top;
static int pending, undo;
static char notice_title[64];
static char notice_lines[3][MENU_NAME + 48];
static volatile bool exit_requested;

static void label(int x, int y, int width, uint32_t color, const char *text)
{
    screen_text(x, y, width, color, text, false);
}

static void label_right(int right, int y, int width, uint32_t color, const char *text)
{
    int actual = screen_text_width(text, false);
    if (actual > width)
        actual = width;
    label(right - actual, y, actual, color, text);
}

static void button(int x, int y, const char *key, const char *action)
{
    int width = screen_text_width(key, false) + 9;
    screen_rect(x, y, width, 16, SELECTED);
    label(x + 4, y - 1, width - 6, TEAL, key);
    label(x + width + 5, y - 1, WIDTH - x - width - 18, WHITE, action);
}

static void draw_header(void)
{
    screen_rect(0, 0, WIDTH, 77, HEADER);
    screen_rect(0, 76, WIDTH, 1, EDGE);
    screen_rect(14, 12, 30, 28, TEAL);
    screen_rect(20, 19, 9, 2, INK);
    screen_rect(20, 25, 7, 2, INK);
    screen_rect(20, 31, 5, 2, INK);
    screen_rect(34, 19, 2, 13, INK);
    screen_rect(31, 29, 8, 2, INK);
    screen_rect(33, 31, 4, 2, INK);
    screen_text(54, 9, 330, WHITE, "A2Z PSP", true);
    label_right(465, 15, 68, MUTED, "v0.6.0");

    int x = 14;
    for (unsigned i = 0; i < 2; ++i) {
        if (!storage.volumes[i].device)
            continue;
        int width = screen_text_width(storage_names[i], false) + 22;
        screen_rect(x, 47, width, 23, i == drive ? SELECTED : PANEL);
        if (i == drive)
            screen_rect(x, 68, width, 2, TEAL);
        label(x + 11, 49, width - 16, i == drive ? WHITE : MUTED, storage_names[i]);
        x += width + 7;
    }
    if (storage.card_redirected)
        label(x + 3, 49, 152, AMBER, "Card redirected");

    const char *status;
    if (prefix_mode == PREFIX_AUTO)
        status = catalog.cat_prefix ? "Auto • CAT_ folders" : "Auto • Any folders";
    else
        status = folder_names[prefix_mode].name;
    label_right(465, 50, 180, TEAL, status);
}

static const MenuGroup *selected_group(void)
{
    return selection && selection <= catalog.group_count ? &catalog.groups[selection - 1] : NULL;
}

static bool uncategorized_selected(void)
{
    const MenuGroup *group = selected_group();
    return group && !*group->folder;
}

static bool has_uncategorized(void)
{
    return catalog.group_count && !*catalog.groups[0].folder;
}

static unsigned destination_count(void)
{
    return catalog.group_count - has_uncategorized();
}

static const MenuGroup *destination_group(unsigned row)
{
    static const MenuGroup empty_uncategorized = { .title = "Uncategorized" };
    if (!has_uncategorized()) {
        if (row == 0)
            return &empty_uncategorized;
        --row;
    }
    if (row >= selection - 1)
        ++row;  /* The selected source group is never a destination. */
    return &catalog.groups[row];
}

static bool same_launch_volume(const char *path)
{
    return strncasecmp(path, executable, 4) == 0 ||
           (storage.card_redirected && drive == SYSTEM_STORAGE);
}

static bool is_running_app(const MenuItem *item)
{
    if (!*executable || item->image)
        return false;
    size_t length = strlen(item->path);
    if (strlen(executable) <= length || executable[length] != '/')
        return false;
    return same_launch_volume(item->path) &&
           strncasecmp(item->path + 4, executable + 4, length - 4) == 0;
}

static bool manual_dirty(void)
{
    const MenuGroup *group = selected_group();
    return view == MANUAL && group &&
           memcmp(manual.rows, manual.saved, group->count * sizeof(*manual.rows)) != 0;
}

static void draw_groups(void)
{
    screen_rect(12, 85, 180, 143, PANEL);
    screen_rect(200, 85, 268, 143, PANEL);
    label(22, 91, 145, MUTED, "Groups");
    label(210, 91, 240, MUTED, "A-Z preview");

    unsigned top = selection - selection % PAGE_ROWS;
    for (unsigned row = 0; row < PAGE_ROWS; ++row) {
        unsigned index = top + row;
        if (index > catalog.group_count)
            break;
        int y = 111 + 18 * row;
        const MenuGroup *group = index ? &catalog.groups[index - 1] : NULL;
        if (selection == index) {
            screen_rect(16, y, 172, 18, SELECTED);
            screen_rect(16, y, 2, 18, TEAL);
        }
        label(23, y, 125, WHITE, group ? group->title : "All groups");
        char count[16];
        snprintf(count, sizeof(count), "%u", group ? group->count : catalog.count);
        label_right(181, y, 38, selection == index ? TEAL : MUTED, count);
    }

    if (pending > 0) {
        label(210, 113, 248, AMBER, "Interrupted sort found.");
        label(210, 135, 248, WHITE, "Start > Recover sort");
        return;
    }
    if (!catalog.group_count) {
        label(210, 113, 248, WHITE, "No games or apps found.");
        label(210, 135, 248, MUTED, "Checked PSP/GAME and ISO.");
        return;
    }

    const MenuGroup *group = selected_group();
    if (!group && catalog.group_count > 1) {
        char summary[72];
        snprintf(summary, sizeof(summary), "%u titles across %u groups",
                 catalog.count, catalog.group_count);
        label(210, 113, 248, WHITE, summary);
        label(210, 135, 248, MUTED, "Each group sorts independently.");
        label(210, 165, 248, TEAL, "Select a group or preview all.");
        return;
    }
    if (!group)
        group = &catalog.groups[0];
    if (!group->count) {
        label(210, 113, 248, WHITE, "This group is empty.");
        label(210, 135, 248, MUTED, "Move titles here from another group.");
        return;
    }
    for (unsigned i = 0; i < PAGE_ROWS && i < group->count; ++i) {
        const MenuItem *item = &catalog.items[group->first + i];
        label(210, 111 + 18 * i, 248, WHITE, item->title);
    }
}

static unsigned preview_rows(void)
{
    const MenuGroup *group = selected_group();
    return group ? group->count : catalog.count + catalog.group_count;
}

static void title_row(unsigned row, const MenuItem *item, bool selected, const char *marker)
{
    int y = 111 + row * 18;
    if (selected) {
        screen_rect(17, y, 446, 18, SELECTED);
        screen_rect(17, y, 2, 18, marker ? AMBER : TEAL);
    } else if (row % 2 == 0) {
        screen_rect(17, y, 446, 18, HEADER);
    }
    label(23, y, 361, WHITE, item->title);
    label_right(454, y, 66, marker || item->filename ? AMBER : MUTED,
                marker ? marker : item->filename ? "File name" : item->image ? "Disc" : "PBP");
}

static void draw_preview(void)
{
    screen_rect(12, 85, 456, 143, PANEL);
    const MenuGroup *selected = selected_group();
    label(22, 91, 314, MUTED, selected ? selected->title : "All groups");
    char count[32];
    unsigned rows = preview_rows();
    if (!rows) {
        label(23, 113, 410, WHITE, "Add titles from Uncategorized.");
        return;
    }
    unsigned end = preview_top + PAGE_ROWS < rows ? preview_top + PAGE_ROWS : rows;
    snprintf(count, sizeof(count), "%u-%u of %u", preview_top + 1, end, rows);
    label_right(457, 91, 100, MUTED, count);

    if (selected) {
        for (unsigned i = preview_top; i < end; ++i)
            title_row(i - preview_top, &catalog.items[selected->first + i], false, NULL);
        return;
    }
    for (unsigned i = 0; i < catalog.group_count; ++i) {
        const MenuGroup *group = &catalog.groups[i];
        unsigned first = group->first + i;
        unsigned last = first + 1 + group->count;
        if (last <= preview_top)
            continue;
        if (first >= end)
            break;
        if (first >= preview_top)
            label(23, 111 + (first - preview_top) * 18, 417, TEAL, group->title);
        unsigned begin = first + 1 > preview_top ? first + 1 : preview_top;
        for (unsigned row = begin; row < last && row < end; ++row)
            title_row(row - preview_top, &catalog.items[group->first + row - first - 1],
                      false, NULL);
    }
}

static void draw_manual(void)
{
    const MenuGroup *group = selected_group();
    screen_rect(12, 85, 456, 143, PANEL);
    label(22, 91, 116, TEAL, "Manual order");
    label(145, 91, 200, MUTED, group->title);
    char position[32];
    snprintf(position, sizeof(position), "%u of %u", manual.cursor + 1, group->count);
    label_right(457, 91, 92, MUTED, position);
    for (unsigned i = manual.top; i < group->count && i < manual.top + PAGE_ROWS; ++i) {
        const MenuItem *item = &catalog.items[group->first + manual.rows[i]];
        bool selected = i == manual.cursor;
        title_row(i - manual.top, item, selected, selected && manual.picked >= 0 ? "Moving" : NULL);
    }
}

static char key_character(unsigned key)
{
    char c = keyboard_keys[key];
    return keyboard.uppercase && c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
}

static bool group_action_available(GroupAction action)
{
    unsigned count = selected_group()->count;
    return action == GROUP_RENAME || (action == GROUP_MOVE ? count > 0 : count == 0);
}

static void draw_group_actions(void)
{
    static const char *const actions[] = { "Move titles", "Rename group", "Delete empty group" };
    const MenuGroup *group = selected_group();
    screen_rect(12, 85, 456, 143, PANEL);
    label(22, 91, 119, TEAL, "Manage group");
    label(148, 91, 296, MUTED, group->title);
    for (unsigned i = 0; i < GROUP_ACTION_COUNT; ++i) {
        int y = 115 + i * 27;
        if (i == group_action) {
            screen_rect(17, y - 1, 446, 23, SELECTED);
            screen_rect(17, y - 1, 2, 23, TEAL);
        }
        label(24, y, 413, group_action_available(i) ? WHITE : MUTED, actions[i]);
    }
    label(24, 202, 421, MUTED, group->folder);
}

static void draw_keyboard(void)
{
    screen_rect(12, 85, 456, 143, PANEL);
    label(22, 91, 100, TEAL, keyboard.rename ? "New name" : "Group name");
    screen_rect(122, 88, 336, 22, HEADER);
    const char *text = keyboard.text;
    while (screen_text_width(text, false) > 319) {
        do {
            ++text;
        } while (((unsigned char)*text & 0xc0) == 0x80);
    }
    label(130, 90, 320, *text ? WHITE : MUTED, *text ? text : "Type a name");

    for (unsigned key = 0; key < KEY_ROWS * KEY_COLUMNS; ++key) {
        int x = 17 + 45 * (key % KEY_COLUMNS);
        int y = 116 + 26 * (key / KEY_COLUMNS);
        char character[] = { key_character(key), '\0' };
        const char *name = character[0] == ' ' ? "Space" : character;
        bool focused = keyboard.key == key;
        screen_rect(x, y, 43, 22, focused ? TEAL : HEADER);
        int width = screen_text_width(name, false);
        label(x + (43 - width) / 2, y + 2, width + 1, focused ? INK : WHITE, name);
    }
}

static void draw_move_titles(void)
{
    const MenuGroup *group = selected_group();
    char count[40];
    snprintf(count, sizeof(count), "%u selected", move.count);
    screen_rect(12, 85, 456, 143, PANEL);
    label(22, 91, 93, TEAL, "Select titles");
    label(120, 91, 214, MUTED, group->title);
    label_right(457, 91, 105, MUTED, count);
    for (unsigned i = move.titles.top; i < group->count && i < move.titles.top + PAGE_ROWS; ++i) {
        const MenuItem *item = &catalog.items[group->first + i];
        const char *marker = move.selected[i] ? "Selected" : is_running_app(item) ? "Running" : NULL;
        title_row(i - move.titles.top, item, i == move.titles.cursor, marker);
    }
}

static void draw_move_groups(void)
{
    screen_rect(12, 85, 456, 143, PANEL);
    label(22, 91, 314, TEAL, "Choose a destination group");
    unsigned count = destination_count();
    for (unsigned row = 0; row < PAGE_ROWS && move.group.top + row < count; ++row) {
        unsigned index = move.group.top + row;
        const MenuGroup *group = destination_group(index);
        int y = 111 + row * 18;
        if (index == move.group.cursor) {
            screen_rect(17, y, 446, 18, SELECTED);
            screen_rect(17, y, 2, 18, TEAL);
        }
        label(23, y, 236, WHITE, group->title);
        label_right(454, y, 190, MUTED, group->folder);
    }
}

static void draw_about(void)
{
    screen_rect(12, 85, 456, 143, PANEL);
    screen_text(24, 94, 416, WHITE, "About", true);
    label(24, 132, 416, TEAL, "Developer");
    screen_text(24, 153, 416, WHITE, "Reto", true);
    label(24, 185, 416, MUTED, "RefurbedTech");
    label(24, 205, 416, MUTED, "github.com/RT-Online/A2Z-PSP");
}

static void option_row(unsigned row, bool selected, const char *name, const char *detail)
{
    int y = 111 + 18 * row;
    if (selected) {
        screen_rect(17, y, 446, 18, SELECTED);
        screen_rect(17, y, 2, 18, TEAL);
    }
    label(23, y, detail ? 162 : 414, WHITE, name);
    if (detail)
        label_right(454, y, 260, MUTED, detail);
}

static void draw_options(void)
{
    screen_rect(12, 85, 456, 143, PANEL);
    label(22, 91, 415, TEAL, "App menu");
    for (unsigned i = 0; i < options.count; ++i) {
        Option action = options.rows[i];
        const char *name = action == OPTION_RESTORE && pending > 0 ? "Recover sort" : option_names[action];
        const char *detail = action == OPTION_FOLDERS ? folder_names[prefix_mode].name : NULL;
        option_row(i, i == options.position.cursor, name, detail);
    }
}

static void draw_folder_names(void)
{
    screen_rect(12, 85, 456, 143, PANEL);
    label(22, 91, 415, TEAL, "Category folders");
    for (unsigned i = 0; i < sizeof(folder_names) / sizeof(*folder_names); ++i)
        option_row(i, i == folder_position.cursor, folder_names[i].name, folder_names[i].description);
    label(23, 187, 423, MUTED, "Choose which folder names qualify as groups here.");
}

static void page_hint(int x, unsigned rows)
{
    if (rows > PAGE_ROWS)
        label(x, 253, 174, MUTED, "Left/Right pages");
}

static void draw_footer(void)
{
    screen_rect(0, 233, WIDTH, 39, HEADER);
    screen_rect(0, 232, WIDTH, 1, EDGE);
    button(356, 254, "Select", "Exit");

    if (view == GROUPS || view == PREVIEW) {
        const MenuGroup *group = selected_group();
        if (view == GROUPS ? catalog.group_count > 0 : (group ? group->count : catalog.count) > 0)
            button(15, 235, "X", view == GROUPS ? "Preview" : "Apply A-Z");
        if (group && group->count > 1)
            button(126, 235, "□", "Manual");
        if (catalog.categories.detected && group)
            button(230, 235, "△", *group->folder ? "Manage group" : "Move titles");
        if (view == GROUPS) {
            button(364, 235, "Start", "Menu");
            bool has_both = storage.volumes[MEMORY_STICK].device && storage.volumes[SYSTEM_STORAGE].device;
            if (has_both || storage.card_redirected)
                button(15, 254, "L/R", has_both ? "Storage" : "Card help");
            page_hint(has_both || storage.card_redirected ? 142 : 15, catalog.group_count + 1);
        } else {
            button(397, 235, "O", "Back");
            page_hint(15, preview_rows());
        }
    } else if (view == MANUAL) {
        bool picked = manual.picked >= 0;
        button(15, 235, "X", picked ? "Place" : "Pick up");
        button(126, 235, "□", "Save");
        button(picked ? 341 : 397, 235, "O", picked ? "Cancel move" : "Back");
        if (picked)
            label(15, 253, 204, MUTED, "Up/Down moves the title.");
        else
            page_hint(15, selected_group()->count);
        if (manual_dirty())
            label_right(340, 253, 155, AMBER, "Unsaved changes");
    } else if (view == OPTIONS || view == FOLDER_NAMES || view == MANAGE_GROUP || view == ABOUT) {
        if (view != ABOUT)
            button(15, 235, "X", view == FOLDER_NAMES ? "Apply" : "Choose");
        button(397, 235, "O", "Back");
    } else if (view == NAME_GROUP) {
        button(15, 235, "X", "Type");
        button(82, 235, "□", "Backspace");
        button(209, 235, "△", "Case");
        button(310, 235, "Start", "Preview");
        button(15, 254, "O", "Back");
    } else {
        bool marking = view == PICK_TITLES;
        button(15, 235, "X", marking ? "Mark title" : "Choose group");
        if (marking && move.count)
            button(126, 235, "□", "Choose group");
        button(397, 235, "O", "Back");
        page_hint(15, marking ? selected_group()->count : destination_count());
    }
}

static void draw_workspace(void)
{
    screen_begin(BACKGROUND);
    draw_header();
    if (view == GROUPS)
        draw_groups();
    else if (view == PREVIEW)
        draw_preview();
    else if (view == MANUAL)
        draw_manual();
    else if (view == OPTIONS)
        draw_options();
    else if (view == FOLDER_NAMES)
        draw_folder_names();
    else if (view == ABOUT)
        draw_about();
    else if (view == MANAGE_GROUP)
        draw_group_actions();
    else if (view == NAME_GROUP)
        draw_keyboard();
    else if (view == PICK_TITLES)
        draw_move_titles();
    else
        draw_move_groups();
    draw_footer();
}

static void modal(const char *heading, const char *a, const char *b, const char *c,
                  const char *accept, bool cancel)
{
    screen_darken();
    screen_rect(34, 61, 412, 149, EDGE);
    screen_rect(35, 62, 410, 147, PANEL);
    screen_rect(35, 62, 410, 2, TEAL);
    screen_text(52, 73, 376, WHITE, heading, true);
    label(52, 108, 376, WHITE, a);
    label(52, 130, 376, MUTED, b);
    label(52, 151, 376, MUTED, c);
    button(52, 180, "X", accept);
    if (cancel)
        button(330, 180, "O", "Cancel");
}

static void draw(void)
{
    draw_workspace();
    if (dialog == APPLY) {
        const MenuGroup *group = selected_group();
        bool custom = view == MANUAL;
        modal(custom ? "Save manual order?" : "Apply A-Z order?",
              group ? group->title : "All groups on this storage",
              "The current timestamps will be saved.",
              "Undo can restore the previous order.", custom ? "Save" : "Apply", true);
    } else if (dialog == UNDO) {
        modal("Undo the last sort?", "Restore the dates saved before the last sort.",
              "Items that were moved or changed will be skipped.", "", "Restore", true);
    } else if (dialog == RECOVER) {
        modal("Recover a sort?", "A sort ended before it finished.",
              "Restore the original dates before sorting again.", "", "Recover", true);
    } else if (dialog == DISCARD) {
        modal("Discard manual changes?", "This manual order has unsaved changes.",
              "", "", "Discard", true);
    } else if (dialog == EXIT) {
        modal("Exit A2Z PSP?", "Return to the PSP Game menu.",
              manual_dirty() ? "Unsaved manual changes will be discarded." : "",
              "", "Exit", true);
    } else if (dialog == CREATE_GROUP) {
        modal("Create this group?", new_category.title, new_category.folder,
              storage_names[drive], "Create", true);
    } else if (dialog == RENAME_GROUP) {
        modal("Rename this group?", selected_group()->folder, new_category.folder,
              storage_names[drive], "Rename", true);
    } else if (dialog == DELETE_GROUP) {
        const MenuGroup *group = selected_group();
        modal("Delete this empty group?", group->title, group->folder,
              storage_names[drive], "Delete", true);
    } else if (dialog == MOVE_TITLES) {
        char count[48];
        snprintf(count, sizeof(count), "Move %u %s into this group.", move.count,
                 move.count == 1 ? "title" : "titles");
        const MenuGroup *target = destination_group(move.group.cursor);
        modal("Move selected titles?", target->title, count, target->folder, "Move", true);
    } else if (dialog == NOTICE) {
        modal(notice_title, notice_lines[0], notice_lines[1], notice_lines[2], "OK", false);
    }
    screen_present();
}

static void progress(const char *phase, unsigned done, unsigned total)
{
    static uint64_t last_time;
    static const char *last_phase;
    uint64_t now = sceKernelGetSystemTimeWide();
    if (phase == last_phase && done && done < total && now - last_time < 80000)
        return;
    if (phase == last_phase && !total && done && now - last_time < 80000)
        return;
    last_time = now;
    last_phase = phase;
    scePowerTick(0);

    draw_workspace();
    screen_darken();
    screen_rect(55, 79, 370, 115, PANEL);
    screen_rect(55, 79, 370, 2, TEAL);
    screen_text(72, 92, 336, WHITE, phase, true);
    char status[48];
    if (total) {
        snprintf(status, sizeof(status), "%u / %u", done, total);
        screen_rect(72, 161, 336, 5, EDGE);
        screen_rect(72, 161, 336 * done / total, 5, TEAL);
    } else if (done) {
        snprintf(status, sizeof(status), "%u titles", done);
    } else {
        snprintf(status, sizeof(status), "%s", storage_names[drive]);
    }
    label(72, 130, 336, MUTED, status);
    screen_present();
}

static void notice(const char *heading, const char *a, const char *b, const char *c)
{
    snprintf(notice_title, sizeof(notice_title), "%s", heading);
    snprintf(notice_lines[0], sizeof(notice_lines[0]), "%s", a);
    snprintf(notice_lines[1], sizeof(notice_lines[1]), "%s", b);
    snprintf(notice_lines[2], sizeof(notice_lines[2]), "%s", c);
    dialog = NOTICE;
}

static void update_backups(void)
{
    const char *device = storage.volumes[drive].device;
    pending = backup_status(device, true);
    undo = backup_status(device, false);
}

static void rescan(void)
{
    selection = preview_top = 0;
    view = GROUPS;
    storage = storage_probe(internal_launch, redirection);
    StorageId other = drive == MEMORY_STICK ? SYSTEM_STORAGE : MEMORY_STICK;
    if (!storage.volumes[drive].device && storage.volumes[other].device)
        drive = other;
    progress("Scanning storage", 0, 0);
    int status = catalog_scan(&catalog, storage.volumes[drive].device, prefix_mode, progress);
    update_backups();
    if (status < 0) {
        char error[32];
        snprintf(error, sizeof(error), "Storage error %08X", (unsigned)status);
        notice("Couldn't scan storage", "Check that the storage is available.",
               error, "Start > Rescan storage");
    }
}

static bool select_folder(const char *folder)
{
    for (unsigned i = 0; i < catalog.group_count; ++i) {
        if (!strcmp(catalog.groups[i].folder, folder)) {
            selection = i + 1;
            return true;
        }
    }
    return false;
}

static bool rescan_preserving_group(void)
{
    const MenuGroup *group = selected_group();
    bool had_group = group != NULL;
    char folder[MENU_NAME];
    if (had_group)
        strcpy(folder, group->folder);
    StorageId previous_drive = drive;
    rescan();
    return previous_drive == drive && (!had_group || select_folder(folder));
}

static void open_options(void)
{
    options.count = 0;
    options.position = (ListPosition){0};
    if (pending > 0)
        options.rows[options.count++] = OPTION_RESTORE;
    if (catalog.categories.detected)
        options.rows[options.count++] = OPTION_NEW_GROUP;
    if (pending <= 0 && undo > 0)
        options.rows[options.count++] = OPTION_RESTORE;
    options.rows[options.count++] = OPTION_RESCAN;
    options.rows[options.count++] = OPTION_FOLDERS;
    options.rows[options.count++] = OPTION_ABOUT;
    view = OPTIONS;
}

static const char *category_error(int status, char out[40])
{
    switch (status) {
    case MENU_CATEGORY_NAME: return "Choose a valid group name.";
    case MENU_CATEGORY_EXISTS: return "A group or folder already uses that name.";
    case MENU_CATEGORY_NUMBERS: return "All group numbers from 00 to 99 are in use.";
    case MENU_CATEGORY_PATH: return "A group path is too long for Folders mode.";
    case MENU_CATEGORY_TARGET: return "The group is unavailable on this storage.";
    case MENU_CATEGORY_COLLISION: return "This group already has a file or folder with that name.";
    case MENU_CATEGORY_CHANGED: return "The storage changed. Check the selection again.";
    case MENU_CATEGORY_COUNT: return "Categories Lite Folders mode has eight group slots.";
    case MENU_CATEGORY_NOT_EMPTY: return "This group still contains files or folders.";
    case MENU_CATEGORY_UNCHANGED: return "This is already the group name.";
    case MENU_CATEGORY_ROLLBACK: return "Couldn't restore all original group folders.";
    default:
        snprintf(out, 40, "Storage error %08X", (unsigned)status);
        return out;
    }
}

static void update_executable_folder(const char *device, const char *old_folder, const char *new_folder)
{
    char previous[MENU_PATH];
    int length = snprintf(previous, sizeof(previous), "%s%s/%s", device, game_roots[0], old_folder);
    if (!*executable || !same_launch_volume(device) || executable[length] != '/' ||
        strncasecmp(previous + 4, executable + 4, length - 4) ||
        !strchr(executable + length + 1, '/'))
        return;

    char current[MENU_PATH];
    int written = snprintf(current, sizeof(current), "%.4s%s/%s%s", executable,
                           game_roots[0], new_folder, executable + length);
    if (written >= 0 && written < MENU_PATH)
        strcpy(executable, current);
}

static void finish_category_name(bool rename)
{
    dialog = CLOSED;
    const char *device = storage.volumes[drive].device;
    char previous[MENU_NAME] = "";
    if (rename)
        strcpy(previous, selected_group()->folder);
    int status = rename ? category_rename(device, &catalog.categories, previous, &new_category) :
                          category_create(device, &catalog.categories, &new_category);
    if (status < 0) {
        char error[40];
        if (status == MENU_CATEGORY_ROLLBACK) {
            rescan();
            select_folder(previous);
        }
        notice(rename ? "Couldn't rename group" : "Couldn't create group", category_error(status, error),
               status == MENU_CATEGORY_ROLLBACK ? "Check the group folders under PSP/GAME and ISO." : "",
               "");
        return;
    }
    if (rename)
        update_executable_folder(device, previous, new_category.folder);
    rescan();
    select_folder(new_category.folder);
    if (dialog == CLOSED)
        notice(rename ? "Group renamed" : "Group created", new_category.folder,
               rename ? "Restart VSH if the Game menu shows the old list." :
                        "Add a title to show it in the Game menu.", "");
}

static void finish_category_delete(void)
{
    dialog = CLOSED;
    char folder[MENU_NAME];
    strcpy(folder, selected_group()->folder);
    int status = category_delete(storage.volumes[drive].device, &catalog.categories, folder);
    if (status < 0) {
        char error[40];
        if (status == MENU_CATEGORY_ROLLBACK) {
            rescan();
            select_folder(folder);
        }
        notice("Couldn't delete group", category_error(status, error), folder, "");
        return;
    }
    rescan();
    if (dialog == CLOSED)
        notice("Group deleted", folder, "", "");
}

static void finish_category_move(void)
{
    dialog = CLOSED;
    const MenuGroup *source = selected_group();
    const MenuGroup *target = destination_group(move.group.cursor);
    CategoryMoveResult result = category_move(&storage.volumes[drive], &catalog, source,
                                              move.selected, target);
    char focus[MENU_NAME], destination[MENU_NAME], item[MENU_NAME] = "";
    strcpy(focus, result.error ? source->folder : target->folder);
    strcpy(destination, *target->folder ? target->folder : target->title);
    if (result.item)
        strcpy(item, result.item->title);
    if (result.moved) {
        rescan();
        select_folder(focus);
    }

    char count[48], error[40];
    if (result.error) {
        snprintf(count, sizeof(count), "Moved %u of %u titles.", result.moved, move.count);
        notice("Move couldn't finish", category_error(result.error, error), item, count);
    } else if (dialog == CLOSED) {
        snprintf(count, sizeof(count), "Moved %u %s.", result.moved,
                 result.moved == 1 ? "title" : "titles");
        notice("Titles moved", count, destination, "Restart VSH if the Game menu shows the old list.");
    }
}

static const char *order_error(int status, char message[64])
{
    switch (status) {
    case MENU_BAD_BACKUP: return "The saved dates could not be verified.";
    case MENU_FILE_CHANGED: return "An entry changed. Rescan and try again.";
    case MENU_DATES_UNCHANGED: return "Storage did not keep the new dates.";
    case MENU_RECOVERY_REQUIRED: return "Recover the interrupted sort first.";
    case MENU_BAD_DATES: return "An entry has an invalid timestamp.";
    case MENU_INVALID_ORDER: return "The requested order is invalid.";
    default:
        snprintf(message, 64, "Storage error %08X", (unsigned)status);
        return message;
    }
}

static void finish_action(Dialog action)
{
    const StorageVolume *volume = &storage.volumes[drive];
    bool manual_sort = action == APPLY && view == MANUAL;
    dialog = CLOSED;
    OrderResult result = action == APPLY ?
        order_apply(volume, &catalog, (int)selection - 1, manual_sort ? manual.rows : NULL, progress) :
        order_restore(volume, action == RECOVER, progress);
    update_backups();
    if (view == OPTIONS)
        view = GROUPS;
    if (manual_sort && !result.error)
        memcpy(manual.saved, manual.rows, selected_group()->count * sizeof(*manual.rows));

    if (result.error) {
        char error[64], skipped[64];
        const char *hint = pending > 0 ? "Start > Recover sort on the group list." : "";
        if (result.rolled_back) {
            if (result.skipped) {
                snprintf(skipped, sizeof(skipped), "Restored dates. %u missing or changed.", result.skipped);
                hint = skipped;
            } else {
                hint = "Original dates restored.";
            }
        }
        notice(action == APPLY ? "Sort couldn't finish" : "Restore couldn't finish",
               order_error(result.error, error), result.item, hint);
    } else if (action == APPLY && !result.changed) {
        notice(manual_sort ? "Order is unchanged" : "Already in A-Z order",
               "The selected titles are already in order.", "", "");
    } else if (action == APPLY) {
        char changed[44];
        snprintf(changed, sizeof(changed), "Updated %u entries.", result.changed);
        notice(manual_sort ? "Manual order saved" : "A-Z order applied",
               changed, "Return to the Game menu to see the order.",
               "If the list is cached, restart the XMB.");
    } else {
        char details[68], skipped[68] = "";
        snprintf(details, sizeof(details), "Restored dates for %u entries.", result.changed);
        if (result.skipped)
            snprintf(skipped, sizeof(skipped), "%u missing or changed entries skipped.", result.skipped);
        notice("Original order restored", details, skipped, "Return to the Game menu to see the order.");
    }
}

static void scroll_preview(int amount)
{
    int bottom = (int)preview_rows() - PAGE_ROWS;
    if (bottom < 0)
        bottom = 0;
    int next = (int)preview_top + amount;
    preview_top = (unsigned)(next < 0 ? 0 : next > bottom ? bottom : next);
}

static void move_group(int amount)
{
    int next = (int)selection + amount;
    if (next < 0)
        next = 0;
    if (next > (int)catalog.group_count)
        next = (int)catalog.group_count;
    selection = (unsigned)next;
}

static void open_manual(void)
{
    const MenuGroup *group = selected_group();
    if (!group || group->count < 2)
        return;
    if (pending > 0) {
        dialog = RECOVER;
        return;
    }

    progress("Reading current order", 0, 0);
    OrderResult result = order_read_group(&catalog, group, manual.rows, progress);
    if (result.error) {
        char error[64];
        notice("Couldn't open manual order", order_error(result.error, error), result.item, "");
        return;
    }
    memcpy(manual.saved, manual.rows, group->count * sizeof(*manual.rows));
    manual.cursor = manual.top = 0;
    manual.picked = -1;
    group_back = view;
    view = MANUAL;
}

static void move_manual_to(int next)
{
    int count = (int)selected_group()->count;
    if (next < 0)
        next = 0;
    if (next >= count)
        next = count - 1;
    unsigned from = manual.cursor;
    unsigned to = (unsigned)next;
    if (manual.picked >= 0) {
        unsigned row = manual.rows[from];
        if (to > from)
            memmove(&manual.rows[from], &manual.rows[from + 1],
                    (to - from) * sizeof(*manual.rows));
        else if (to < from)
            memmove(&manual.rows[to + 1], &manual.rows[to],
                    (from - to) * sizeof(*manual.rows));
        manual.rows[to] = row;
    }
    manual.cursor = to;
    if (to < manual.top)
        manual.top = to;
    if (to >= manual.top + PAGE_ROWS)
        manual.top = to - PAGE_ROWS + 1;
}

static void handle_manual(unsigned buttons)
{
    int cursor = (int)manual.cursor;
    if (buttons & PSP_CTRL_CIRCLE) {
        if (manual.picked >= 0) {
            move_manual_to(manual.picked);
            manual.picked = -1;
        } else if (manual_dirty()) {
            dialog = DISCARD;
        } else {
            view = group_back;
        }
    } else if (buttons & PSP_CTRL_CROSS) {
        manual.picked = manual.picked < 0 ? cursor : -1;
    } else if (buttons & PSP_CTRL_SQUARE) {
        manual.picked = -1;
        if (pending > 0)
            dialog = RECOVER;
        else if (manual_dirty())
            dialog = APPLY;
        else
            notice("Order is unchanged", "Pick up a title with X and move it with Up/Down.", "", "");
    } else if (buttons & PSP_CTRL_UP) {
        move_manual_to(cursor - 1);
    } else if (buttons & PSP_CTRL_DOWN) {
        move_manual_to(cursor + 1);
    } else if ((buttons & PSP_CTRL_LEFT) && manual.picked < 0) {
        move_manual_to(cursor - PAGE_ROWS);
    } else if ((buttons & PSP_CTRL_RIGHT) && manual.picked < 0) {
        move_manual_to(cursor + PAGE_ROWS);
    }
}

static bool category_tools_ready(bool needs_group)
{
    if (pending > 0) {
        dialog = RECOVER;
        return false;
    }
    if (catalog.cat_prefix != catalog.categories.cat_prefix) {
        View previous = view;
        prefix_mode = PREFIX_AUTO;
        bool same_group = rescan_preserving_group();
        if (dialog != CLOSED)
            return false;
        if (needs_group && !same_group) {
            notice("Group unavailable", "This group doesn't match the plugin's folder setting.", "", "");
            return false;
        }
        view = previous;
    }
    return dialog == CLOSED && catalog.categories.detected;
}

static void open_category_name(bool rename)
{
    if (!category_tools_ready(rename))
        return;
    keyboard.text[0] = '\0';
    if (rename) {
        const char *title = category_title_part(selected_group()->folder);
        if (strlen(title) <= CATEGORY_NAME_MAX)
            strcpy(keyboard.text, title);
    }
    keyboard.length = strlen(keyboard.text);
    keyboard.key = 2 * KEY_COLUMNS;
    keyboard.uppercase = true;
    keyboard.rename = rename;
    view = NAME_GROUP;
}

static void open_move(void)
{
    if (!destination_count()) {
        notice("Create a group first", "Start > New group on the group list.", "", "");
        return;
    }
    if (!selected_group()->count)
        return;
    memset(&move, 0, sizeof(move));
    view = PICK_TITLES;
}

static void open_group_actions(void)
{
    if (!catalog.categories.detected || !selected_group() || !category_tools_ready(true))
        return;
    group_back = view;
    if (uncategorized_selected()) {
        open_move();
    } else {
        group_action = GROUP_MOVE;
        view = MANAGE_GROUP;
    }
}

static void handle_group_actions(unsigned buttons)
{
    if (buttons & PSP_CTRL_CIRCLE) {
        view = group_back;
    } else if ((buttons & PSP_CTRL_UP) && group_action > GROUP_MOVE) {
        --group_action;
    } else if ((buttons & PSP_CTRL_DOWN) && group_action < GROUP_ACTION_COUNT - 1) {
        ++group_action;
    } else if (buttons & PSP_CTRL_CROSS) {
        if (group_action == GROUP_RENAME) {
            open_category_name(true);
        } else if (group_action == GROUP_MOVE && group_action_available(group_action)) {
            open_move();
        } else if (group_action == GROUP_DELETE) {
            if (group_action_available(group_action))
                dialog = DELETE_GROUP;
            else
                notice("Group still has titles", "Move the titles out before deleting this group.", "", "");
        }
    }
}

static void handle_keyboard(unsigned buttons)
{
    if (buttons & PSP_CTRL_CIRCLE) {
        if (keyboard.rename)
            view = MANAGE_GROUP;
        else
            open_options();
    } else if (buttons & PSP_CTRL_START) {
        const char *previous = keyboard.rename ? selected_group()->folder : NULL;
        int status = category_plan(storage.volumes[drive].device, &catalog.categories,
                                   keyboard.text, previous, &new_category);
        if (status >= 0) {
            dialog = keyboard.rename ? RENAME_GROUP : CREATE_GROUP;
        } else {
            char error[40];
            notice("Choose a group name", category_error(status, error), "", "");
        }
    } else if ((buttons & PSP_CTRL_CROSS) && keyboard.length < CATEGORY_NAME_MAX) {
        keyboard.text[keyboard.length++] = key_character(keyboard.key);
        keyboard.text[keyboard.length] = '\0';
    } else if ((buttons & PSP_CTRL_SQUARE) && keyboard.length) {
        do {
            --keyboard.length;
        } while (((unsigned char)keyboard.text[keyboard.length] & 0xc0) == 0x80 && keyboard.length);
        keyboard.text[keyboard.length] = '\0';
    } else if (buttons & PSP_CTRL_TRIANGLE) {
        keyboard.uppercase = !keyboard.uppercase;
    } else {
        unsigned row = keyboard.key / KEY_COLUMNS;
        unsigned column = keyboard.key % KEY_COLUMNS;
        if (buttons & PSP_CTRL_UP)
            row = (row + KEY_ROWS - 1) % KEY_ROWS;
        else if (buttons & PSP_CTRL_DOWN)
            row = (row + 1) % KEY_ROWS;
        else if (buttons & PSP_CTRL_LEFT)
            column = (column + KEY_COLUMNS - 1) % KEY_COLUMNS;
        else if (buttons & PSP_CTRL_RIGHT)
            column = (column + 1) % KEY_COLUMNS;
        keyboard.key = row * KEY_COLUMNS + column;
    }
}

static void scroll_choices(ListPosition *list, unsigned count, unsigned buttons)
{
    int next = (int)list->cursor;
    if (buttons & PSP_CTRL_UP)
        --next;
    else if (buttons & PSP_CTRL_DOWN)
        ++next;
    else if (buttons & PSP_CTRL_LEFT)
        next -= PAGE_ROWS;
    else if (buttons & PSP_CTRL_RIGHT)
        next += PAGE_ROWS;
    if (next < 0)
        next = 0;
    if ((unsigned)next >= count)
        next = (int)count - 1;
    list->cursor = (unsigned)next;
    if (list->cursor < list->top)
        list->top = list->cursor;
    if (list->cursor >= list->top + PAGE_ROWS)
        list->top = list->cursor - PAGE_ROWS + 1;
}

static void handle_move(unsigned buttons)
{
    if (buttons & PSP_CTRL_CIRCLE) {
        if (view == PICK_GROUP)
            view = PICK_TITLES;
        else
            view = uncategorized_selected() ? group_back : MANAGE_GROUP;
    } else if (view == PICK_GROUP) {
        if (buttons & PSP_CTRL_CROSS)
            dialog = MOVE_TITLES;
        else
            scroll_choices(&move.group, destination_count(), buttons);
    } else if (buttons & PSP_CTRL_CROSS) {
        const MenuItem *item = &catalog.items[selected_group()->first + move.titles.cursor];
        if (is_running_app(item)) {
            notice("A2Z PSP is running", "Quit the app before moving this copy.", "", "");
            return;
        }
        bool *selected = &move.selected[move.titles.cursor];
        *selected = !*selected;
        if (*selected)
            ++move.count;
        else
            --move.count;
    } else if ((buttons & PSP_CTRL_SQUARE) && move.count) {
        view = PICK_GROUP;
    } else {
        scroll_choices(&move.titles, selected_group()->count, buttons);
    }
}

static void handle_options(unsigned buttons)
{
    if (buttons & PSP_CTRL_CIRCLE) {
        view = GROUPS;
    } else if (buttons & PSP_CTRL_CROSS) {
        switch (options.rows[options.position.cursor]) {
        case OPTION_NEW_GROUP:
            open_category_name(false);
            break;
        case OPTION_RESTORE:
            dialog = pending > 0 ? RECOVER : UNDO;
            break;
        case OPTION_RESCAN:
            rescan_preserving_group();
            break;
        case OPTION_FOLDERS:
            folder_position = (ListPosition){ .cursor = prefix_mode };
            view = FOLDER_NAMES;
            break;
        case OPTION_ABOUT:
            view = ABOUT;
            break;
        case OPTION_COUNT:
            break;
        }
    } else {
        scroll_choices(&options.position, options.count, buttons);
    }
}

static void handle_folder_names(unsigned buttons)
{
    if (buttons & PSP_CTRL_CIRCLE) {
        view = OPTIONS;
    } else if (buttons & PSP_CTRL_CROSS) {
        PrefixMode chosen = (PrefixMode)folder_position.cursor;
        if (chosen != prefix_mode) {
            prefix_mode = chosen;
            rescan_preserving_group();
        } else {
            view = GROUPS;
        }
    } else {
        scroll_choices(&folder_position, sizeof(folder_names) / sizeof(*folder_names), buttons);
    }
}

static void handle_input(unsigned buttons)
{
    if (dialog == EXIT) {
        if (buttons & PSP_CTRL_CIRCLE)
            dialog = dialog_before_exit;
        else if (buttons & PSP_CTRL_CROSS)
            exit_requested = true;
        return;
    }
    if (buttons & PSP_CTRL_SELECT) {
        dialog_before_exit = dialog;
        dialog = EXIT;
        return;
    }
    if (dialog != CLOSED) {
        if (buttons & PSP_CTRL_CIRCLE)
            dialog = CLOSED;
        else if (buttons & PSP_CTRL_CROSS) {
            if (dialog == NOTICE)
                dialog = CLOSED;
            else if (dialog == DISCARD) {
                view = group_back;
                dialog = CLOSED;
            } else if (dialog == CREATE_GROUP || dialog == RENAME_GROUP) {
                finish_category_name(dialog == RENAME_GROUP);
            } else if (dialog == DELETE_GROUP) {
                finish_category_delete();
            } else if (dialog == MOVE_TITLES) {
                finish_category_move();
            } else {
                finish_action(dialog);
            }
        }
        return;
    }
    if (view == PREVIEW) {
        if (buttons & PSP_CTRL_CIRCLE)
            view = GROUPS;
        else if (buttons & PSP_CTRL_CROSS) {
            const MenuGroup *group = selected_group();
            if (group ? group->count : catalog.count)
                dialog = pending > 0 ? RECOVER : APPLY;
        } else if (buttons & PSP_CTRL_SQUARE)
            open_manual();
        else if (buttons & PSP_CTRL_TRIANGLE)
            open_group_actions();
        else if (buttons & PSP_CTRL_UP)
            scroll_preview(-1);
        else if (buttons & PSP_CTRL_DOWN)
            scroll_preview(1);
        else if (buttons & PSP_CTRL_LEFT)
            scroll_preview(-PAGE_ROWS);
        else if (buttons & PSP_CTRL_RIGHT)
            scroll_preview(PAGE_ROWS);
        return;
    }
    if (view == MANUAL) {
        handle_manual(buttons);
        return;
    }
    if (view == MANAGE_GROUP) {
        handle_group_actions(buttons);
        return;
    }
    if (view == NAME_GROUP) {
        handle_keyboard(buttons);
        return;
    }
    if (view == PICK_TITLES || view == PICK_GROUP) {
        handle_move(buttons);
        return;
    }
    if (view == OPTIONS) {
        handle_options(buttons);
        return;
    }
    if (view == FOLDER_NAMES) {
        handle_folder_names(buttons);
        return;
    }
    if (view == ABOUT) {
        if (buttons & PSP_CTRL_CIRCLE)
            view = OPTIONS;
        return;
    }
    if (buttons & PSP_CTRL_UP)
        move_group(-1);
    else if (buttons & PSP_CTRL_DOWN)
        move_group(1);
    else if ((buttons & PSP_CTRL_LEFT) && catalog.group_count >= PAGE_ROWS)
        move_group(-PAGE_ROWS);
    else if ((buttons & PSP_CTRL_RIGHT) && catalog.group_count >= PAGE_ROWS)
        move_group(PAGE_ROWS);
    else if (buttons & (PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER)) {
        StorageId other = drive == MEMORY_STICK ? SYSTEM_STORAGE : MEMORY_STICK;
        if (storage.volumes[other].device) {
            drive = other;
            rescan();
        } else if (storage.card_redirected) {
            notice("Memory Stick unavailable", "This launch redirects the card to System Storage.",
                   "Install A2Z PSP on the card and launch it", "from Game > Memory Stick.");
        }
    } else if (buttons & PSP_CTRL_CROSS) {
        if (catalog.group_count) {
            view = PREVIEW;
            preview_top = 0;
        } else if (pending > 0) {
            dialog = RECOVER;
        }
    } else if (buttons & PSP_CTRL_TRIANGLE) {
        open_group_actions();
    } else if (buttons & PSP_CTRL_SQUARE) {
        open_manual();
    } else if (buttons & PSP_CTRL_START) {
        open_options();
    }
}

static int request_exit(int count, int arg, void *common)
{
    (void)count;
    (void)arg;
    (void)common;
    exit_requested = true;
    return 0;
}

static int callback_thread(SceSize args, void *arg)
{
    (void)args;
    (void)arg;
    SceUID callback = sceKernelCreateCallback("A2ZPSP exit", request_exit, NULL);
    if (callback >= 0)
        sceKernelRegisterExitCallback(callback);
    sceKernelSleepThreadCB();
    return 0;
}

int main(int argc, char **argv)
{
    SceUID thread = sceKernelCreateThread("A2ZPSP callbacks", callback_thread, 0x11, 0x1000, 0, NULL);
    if (thread >= 0)
        sceKernelStartThread(thread, 0, NULL);
    if (!screen_init()) {
        sceKernelExitGame();
        return 1;
    }
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_DIGITAL);
    if (argc > 0 && strlen(argv[0]) < sizeof(executable))
        strcpy(executable, argv[0]);
    internal_launch = strncasecmp(executable, SYSTEM_DEVICE, 4) == 0;
    redirection = storage_redirection();
    drive = internal_launch ? SYSTEM_STORAGE : MEMORY_STICK;
    rescan();
    draw();

    unsigned last_buttons = 0, last_direction = 0;
    uint64_t repeat_at = 0;
    while (!exit_requested) {
        SceCtrlData pad = {0};
        sceCtrlPeekBufferPositive(&pad, 1);
        unsigned buttons = pad.Buttons & ~last_buttons;
        last_buttons = pad.Buttons;
        unsigned repeatable = PSP_CTRL_UP | PSP_CTRL_DOWN;
        if (view != ABOUT)
            repeatable |= PSP_CTRL_LEFT | PSP_CTRL_RIGHT;
        unsigned direction = pad.Buttons & repeatable;
        uint64_t now = sceKernelGetSystemTimeWide();
        if (direction != last_direction) {
            repeat_at = now + 320000;
            last_direction = direction;
        } else if (direction && now >= repeat_at) {
            buttons |= direction;
            repeat_at = now + 95000;
        }
        if (buttons) {
            handle_input(buttons);
            if (!exit_requested)
                draw();
        } else {
            sceDisplayWaitVblankStart();
        }
    }
    catalog_clear(&catalog);
    sceKernelExitGame();
    return 0;
}
