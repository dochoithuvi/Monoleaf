"""Monoleaf 1.9.0: a page of rows is built without asking for a refresh again for every object in it.

LVGL 9.5.0 tells the display about every object whose layout changes. That event goes through the display's list of
listeners, which holds one entry for each label, so the time grows with the square of the page. All that comes of it is
that the refresh timer runs again; when it already runs there is nothing to tell.

Writes a changed copy of lv_obj_pos.c into the build folder and leaves LVGL's own file alone. Fails when the file is not
the one it was written for, so that another LVGL version is looked at first.
"""
import argparse
from pathlib import Path
import re

BEFORE = """    lv_display_t * disp = lv_obj_get_display(scr);
    lv_display_send_event(disp, LV_EVENT_REFR_REQUEST, NULL);
"""
AFTER = """    lv_display_t * disp = lv_obj_get_display(scr);
    if(disp && disp->refr_timer && !lv_timer_get_paused(disp->refr_timer)) return;
    lv_display_send_event(disp, LV_EVENT_REFR_REQUEST, NULL);
"""


def patched(text):
    if text.count(BEFORE) != 1 or text.count("LV_EVENT_REFR_REQUEST") != 1:
        raise SystemExit("lvgl_layout: lv_obj_pos.c is not the one of LVGL 9.5.0")
    return text.replace(BEFORE, AFTER)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--target", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()

    def full_path(match):
        header = args.target.parent / match[1]
        return f'#include "{header.resolve().as_posix()}"' if header.is_file() else match[0]

    changed = re.sub(r'#include "([^"]+)"', full_path, patched(args.target.read_text(encoding="utf-8")))
    args.output.write_text(changed, encoding="utf-8")
