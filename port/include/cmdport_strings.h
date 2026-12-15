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

/* The table LoadStringW reads: the applet that runs (see applets.c) selects it. */
extern const struct cmdport_string *cmdport_strings_active;

#endif