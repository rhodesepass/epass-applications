#define _GNU_SOURCE
#include "epass/app.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <jansson.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef EPASS_DATA_ROOT
#define EPASS_DATA_ROOT "/root/.epass"
#endif
#ifndef EPASS_CACHE_ROOT
#define EPASS_CACHE_ROOT "/tmp/epass"
#endif

const char *epass_app_dir(void)
{
    static char dir[PATH_MAX];
    if(!dir[0]) {
        char exe[PATH_MAX];
        ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe));
        if(n <= 0 || n >= (ssize_t)sizeof(exe)) return NULL;
        exe[n] = 0;
        char *end = strrchr(exe, '/');
        if(!end) return NULL;
        *end = 0;
        strcpy(dir, exe);
    }
    return dir;
}

static bool join(char *out, size_t size, const char *base, const char *name)
{
    if(!out || !size || !base || !name || !*name || *name == '/') return false;
    for(const char *p = name; *p;) {
        size_t n = strcspn(p, "/");
        if(!n || (n == 1 && *p == '.') || (n == 2 && !strncmp(p, "..", 2))) return false;
        p += n;
        if(*p) ++p;
    }
    int n = snprintf(out, size, "%s/%s", base, name);
    return n > 0 && (size_t)n < size;
}

bool epass_resource(char *out, size_t size, const char *name)
{
    return join(out, size, epass_app_dir(), name);
}

static bool ensure_dir(const char *path)
{
    struct stat st;
    if(mkdir(path, 0700) == 0) return true;
    return errno == EEXIST && !lstat(path, &st) && S_ISDIR(st.st_mode) && st.st_uid == geteuid();
}

static const char *app_subdir(char *dir, const char *root)
{
    if(dir[0]) return dir;
    char path[PATH_MAX];
    if(!epass_resource(path, sizeof(path), "appconfig.json")) return NULL;
    json_t *config = json_load_file(path, JSON_REJECT_DUPLICATES, NULL);
    const char *uuid = json_string_value(json_object_get(config, "uuid"));
    char id[37];
    bool ok = uuid && strlen(uuid) == 36;
    for(int i = 0; ok && i < 36; ++i) {
        bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        id[i] = (char)tolower((unsigned char)uuid[i]);
        ok = dash ? uuid[i] == '-' : isxdigit((unsigned char)uuid[i]) != 0;
    }
    id[36] = 0;
    ok = ok && join(path, sizeof(path), root, id) && ensure_dir(root) && ensure_dir(path);
    json_decref(config);
    if(!ok) return NULL;
    strcpy(dir, path);
    return dir;
}

const char *epass_data_dir(void)
{
    static char dir[PATH_MAX];
    if(!dir[0] && !ensure_dir(EPASS_DATA_ROOT)) return NULL;
    return app_subdir(dir, EPASS_DATA_ROOT "/apps");
}

const char *epass_cache_dir(void)
{
    static char dir[PATH_MAX];
    return app_subdir(dir, EPASS_CACHE_ROOT);
}

bool epass_data_path(char *out, size_t size, const char *name)
{
    return join(out, size, epass_data_dir(), name);
}

static bool setting_path(char path[PATH_MAX], const char *key)
{
    if(!key || !*key || strchr(key, '/')) return false;
    return epass_data_path(path, PATH_MAX, key);
}

bool epass_get_string(const char *key, char *out, size_t size)
{
    char path[PATH_MAX];
    if(!out || !size || !setting_path(path, key)) return false;
    FILE *fp = fopen(path, "r");
    if(!fp) return false;
    size_t n = fread(out, 1, size, fp);
    bool ok = n < size && !ferror(fp) && !memchr(out, 0, n);
    fclose(fp);
    out[ok ? n : 0] = 0;
    return ok;
}

bool epass_set_string(const char *key, const char *value)
{
    char path[PATH_MAX], tmp[PATH_MAX];
    if(!value || !setting_path(path, key) ||
       !epass_data_path(tmp, sizeof(tmp), ".setting-XXXXXX")) return false;
    int fd = mkstemp(tmp);
    if(fd < 0) return false;
    size_t n = strlen(value);
    bool ok = write(fd, value, n) == (ssize_t)n && fsync(fd) == 0;
    if(close(fd) || !ok || rename(tmp, path)) {
        unlink(tmp);
        return false;
    }
    fd = open(epass_data_dir(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if(fd < 0) return false;
    ok = fsync(fd) == 0;
    close(fd);
    return ok;
}

int epass_get_int(const char *key, int fallback)
{
    char buf[32], *end;
    if(!epass_get_string(key, buf, sizeof(buf))) return fallback;
    errno = 0;
    long n = strtol(buf, &end, 10);
    return errno || end == buf || *end || n < INT_MIN || n > INT_MAX ? fallback : (int)n;
}

bool epass_set_int(const char *key, int value)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%d", value);
    return epass_set_string(key, buf);
}
