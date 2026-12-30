/* For the test build of the Windows app only (app-win1-build.sh, gcc -include): the app is unchanged but for two calls.
   GPSDO_TEST_SAVE=FILE answers every "Save as" dialog, so that a test can never write into the user's own folders;
   GPSDO_TEST_DPI=N draws at that scale, e.g. 96 for 100 %. */
#include <winsock2.h>
#include <windows.h>
#include <commdlg.h>
#include <stdlib.h>
#include <string.h>

static inline BOOL test_save_name(OPENFILENAMEA *o)
{
    const char *e = getenv("GPSDO_TEST_SAVE");
    if (!e || strlen(e) >= o->nMaxFile) return FALSE;      /* as Cancel */
    strcpy(o->lpstrFile, e);
    return TRUE;
}

static inline int test_caps(HDC dc, int i)
{
    const char *e = getenv("GPSDO_TEST_DPI");
    return i == LOGPIXELSY && e && atoi(e) >= 96 ? atoi(e) : GetDeviceCaps(dc, i);
}

#define GetSaveFileNameA test_save_name
#define GetDeviceCaps    test_caps
