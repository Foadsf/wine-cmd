/* String tables generated from Wine's .rc files (see scripts/rc2c.py). LGPL-2.1-or-later. */
#ifndef CMDPORT_STRINGS_H
#define CMDPORT_STRINGS_H

struct cmdport_string
{
    unsigned int id;
    const WCHAR *text;
};

extern const struct cmdport_string cmdport_strings[];       /* programs/cmd/cmd.rc */
extern const struct cmdport_string cmdport_start_strings[]; /* programs/start/start.rc */
extern const struct cmdport_string cmdport_attrib_strings[]; /* programs/attrib/attrib.rc */
extern const struct cmdport_string cmdport_find_strings[];    /* programs/find/find.rc */
extern const struct cmdport_string cmdport_findstr_strings[]; /* programs/findstr/findstr.rc */
extern const struct cmdport_string cmdport_xcopy_strings[];   /* programs/xcopy/xcopy.rc */
extern const struct cmdport_string cmdport_timeout_strings[]; /* programs/timeout/timeout.rc */
extern const struct cmdport_string cmdport_reg_strings[];     /* programs/reg/reg.rc */

/* The table LoadStringW reads: the applet that runs (see applets.c) selects it. */
extern const struct cmdport_string *cmdport_strings_active;

#endif