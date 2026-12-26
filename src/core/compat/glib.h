#pragma once

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef char gchar;
typedef int gint;
typedef unsigned int guint;
typedef int gboolean;

static inline const gchar *g_get_user_config_dir(void)
{
	return ".";
}

static inline gchar *g_build_filename(const gchar *first, ...)
{
	(void)first;
	char *out = (char *)malloc(16);
	if (out)
		strcpy(out, ".");
	return out;
}

static inline int g_mkdir_with_parents(const gchar *pathname, int mode)
{
	(void)mode;
	return mkdir(pathname, 0777);
}

static inline void g_free(void *p)
{
	free(p);
}

#ifdef __cplusplus
}
#endif
