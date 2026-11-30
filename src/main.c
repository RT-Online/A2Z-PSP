#include "catalog.h"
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

PSP_MODULE_INFO("A2ZPSP", PSP_MODULE_USER, 0, 3);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(-1024);

#define PAGE_ROWS 6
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

typedef enum { GROUPS, PREVIEW, MANUAL, ABOUT } View;
typedef enum { CLOSED, APPLY, UNDO, RECOVER, DISCARD, EXIT, NOTICE } Dialog;

typedef struct {
    unsigned rows[MENU_LIMIT];
    unsigned saved[MENU_LIMIT];
    unsigned cursor;
    unsigned top;
    int picked;
} ManualOrder;

static const char *const storage_names[] = { "Memory Stick", "System Storage" };
static Storage storage;
static StorageId drive;
static bool internal_launch;
static int redirection;
static Catalog catalog;
static PrefixMode prefix_mode;
static View view;
static Dialog dialog, dialog_before_exit;
static ManualOrder manual;
static unsigned selection, group_top, preview_top;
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
    label_right(465, 15, 68, MUTED, "v0.3.1");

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
        status = prefix_mode == PREFIX_CAT ? "CAT_ folders" : "Any folders";
    label_right(465, 50, 180, TEAL, status);
}

static const MenuGroup *selected_group(void)
{
    return selection && selection <= catalog.group_count ? &catalog.groups[selection - 1] : NULL;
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

    for (unsigned row = 0; row < PAGE_ROWS; ++row) {
        unsigned index = group_top + row;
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
        label(210, 135, 248, WHITE, "Press Triangle to recover.");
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

static void title_row(unsigned row, const MenuItem *item, bool selected, bool picked)
{
    int y = 111 + row * 18;
    if (selected) {
        screen_rect(17, y, 446, 18, SELECTED);
        screen_rect(17, y, 2, 18, picked ? AMBER : TEAL);
    } else if (row % 2 == 0) {
        screen_rect(17, y, 446, 18, HEADER);
    }
    label(23, y, 361, WHITE, item->title);
    label_right(454, y, 66, picked || item->filename ? AMBER : MUTED,
                picked ? "Moving" : item->filename ? "File name" : item->image ? "Disc" : "PBP");
}

static void draw_preview(void)
{
    screen_rect(12, 85, 456, 143, PANEL);
    const MenuGroup *selected = selected_group();
    label(22, 91, 314, MUTED, selected ? selected->title : "All groups");
    char count[32];
    unsigned rows = preview_rows();
    unsigned end = preview_top + PAGE_ROWS < rows ? preview_top + PAGE_ROWS : rows;
    snprintf(count, sizeof(count), "%u-%u of %u", preview_top + 1, end, rows);
    label_right(457, 91, 100, MUTED, count);

    if (selected) {
        for (unsigned i = preview_top; i < end; ++i)
            title_row(i - preview_top, &catalog.items[selected->first + i], false, false);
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
                      false, false);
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
        title_row(i - manual.top, item, selected, selected && manual.picked >= 0);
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

static void draw_footer(void)
{
    screen_rect(0, 233, WIDTH, 39, HEADER);
    screen_rect(0, 232, WIDTH, 1, EDGE);
    if (view == PREVIEW) {
        button(15, 235, "X", "Apply A-Z");
        const MenuGroup *group = selected_group();
        if (group && group->count > 1)
            button(134, 235, "□", "Manual");
        button(260, 235, "O", "Back");
        button(356, 235, "Select", "Exit");
        label(15, 253, 430, MUTED, "D-pad scrolls. Left/Right pages.");
    } else if (view == MANUAL) {
        bool picked = manual.picked >= 0;
        button(15, 235, "X", picked ? "Place" : "Pick up");
        button(116, 235, "□", "Save");
        button(220, 235, "O", picked ? "Cancel move" : "Back");
        button(356, 235, "Select", "Exit");
        label(15, 253, 278, MUTED, picked ? "Up/Down moves the title." :
                                         "Up/Down selects. Left/Right pages.");
        if (manual_dirty())
            label_right(465, 253, 160, AMBER, "Unsaved changes");
    } else if (view == ABOUT) {
        button(15, 238, "O", "Back");
        button(356, 238, "Select", "Exit");
    } else {
        button(15, 235, "X", "Preview");
        button(113, 235, "□", "Prefix");
        if (storage.volumes[MEMORY_STICK].device && storage.volumes[SYSTEM_STORAGE].device)
            button(208, 235, "L/R", "Storage");
        else if (storage.card_redirected)
            button(208, 235, "L/R", "Card help");
        if (pending > 0 || undo > 0)
            button(338, 235, "△", pending > 0 ? "Recover" : "Undo");
        button(15, 254, "Select", "Exit");
        button(113, 254, "Start", "About");
        button(222, 254, "Right", "Rescan");
        if (catalog.filenames) {
            char fallback[48];
            snprintf(fallback, sizeof(fallback), "%u file names", catalog.filenames);
            label_right(465, 253, 134, AMBER, fallback);
        }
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
    else
        draw_about();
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
    selection = group_top = preview_top = 0;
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
               error, "Press Right to scan again.");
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
    if (manual_sort && !result.error)
        memcpy(manual.saved, manual.rows, selected_group()->count * sizeof(*manual.rows));

    if (result.error) {
        char error[64], skipped[64];
        const char *hint = pending > 0 ? "Press Triangle from the group list to recover." : "";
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
    if (next < 0 || next > (int)catalog.group_count)
        return;
    selection = (unsigned)next;
    if (selection < group_top)
        group_top = selection;
    if (selection >= group_top + PAGE_ROWS)
        group_top = selection - PAGE_ROWS + 1;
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
            view = PREVIEW;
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
                view = PREVIEW;
                dialog = CLOSED;
            } else {
                finish_action(dialog);
            }
        }
        return;
    }
    if (view == PREVIEW) {
        if (buttons & PSP_CTRL_CIRCLE)
            view = GROUPS;
        else if (buttons & (PSP_CTRL_START | PSP_CTRL_CROSS))
            dialog = pending > 0 ? RECOVER : APPLY;
        else if (buttons & PSP_CTRL_SQUARE)
            open_manual();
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
    if (view == ABOUT) {
        if (buttons & PSP_CTRL_CIRCLE)
            view = GROUPS;
        return;
    }
    if (buttons & PSP_CTRL_UP)
        move_group(-1);
    else if (buttons & PSP_CTRL_DOWN)
        move_group(1);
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
        if (catalog.count) {
            view = PREVIEW;
            preview_top = 0;
        } else if (pending > 0) {
            dialog = RECOVER;
        }
    } else if (buttons & PSP_CTRL_TRIANGLE) {
        if (pending > 0)
            dialog = RECOVER;
        else if (undo > 0)
            dialog = UNDO;
    } else if (buttons & PSP_CTRL_SQUARE) {
        prefix_mode = (prefix_mode + 1) % 3;
        rescan();
    } else if (buttons & PSP_CTRL_RIGHT) {
        rescan();
    } else if (buttons & PSP_CTRL_START) {
        view = ABOUT;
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
    internal_launch = argc > 0 && argv[0] && strncasecmp(argv[0], SYSTEM_DEVICE, 4) == 0;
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
        if (view == PREVIEW || view == MANUAL)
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
