// What RecompLauncher needs of DarkLauncher and dl.h has no field for, done here so that kit/launcher
// stays as it comes from the DarkLauncher kit. In C, as DarkLauncher, since it reads DarkLauncher's own
// header: if a later one renames or drops what is used here, the build stops with an error.
// Called by Setup (darklauncher.cpp), once DarkLauncher has made its pages.
#include "dl_int.h"

_Static_assert(sizeof dl_base_dir == MAX_PATH, "DarkLauncher's folder is no longer a char[MAX_PATH]");

// The folder DarkLauncher keeps its files in (captures, achievements): this one, not the program's.
void CdSetLauncherFolder(const char *folder) { snprintf(dl_base_dir, sizeof dl_base_dir, "%s" DL_SEP, folder); }

// Takes the Internet page out of the Settings page, while the look for a new version is all it holds.
// False if there was nothing to take out.
bool CdHideUpdatePage(void) {
  DlPage *p = &dl_pages[PG_SETTINGS];
  for (int k = 0; k < p->n && dl_pages[PG_NET].n == 1; k++)
    if (p->rows[k]->kind == DL_PAGE && p->rows[k]->page == PG_NET) {
      p->n--;
      memmove(&p->rows[k], &p->rows[k + 1], sizeof p->rows[0] * (size_t)(p->n - k));
      return true;
    }
  return false;
}
