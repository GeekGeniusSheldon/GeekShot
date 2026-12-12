/* tests/py/test_builder_integration.py: another library's fopen, through the names the program exports */#include <stdio.h>
/* another library's read: fopen through the dynamic lookup, the program's exported name first */
long addon_read(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    char buf[64];
    const long n = (long)fread(buf, 1, sizeof buf, f);
    fclose(f);
    return n;
}
