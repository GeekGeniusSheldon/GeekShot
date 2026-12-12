/* The NFC folder's list holds the first 256 tag files by name whatever order the folder gives them (host/nn_nfp.c
   add_file, cut): 300 names sorted, reversed and shuffled, with a key file, a file no tag's and names that differ by case. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define NFC_MAX 256
typedef struct {
    char name[128];
    char path[600];
} NfcFile;
static NfcFile nfc_files[NFC_MAX];
static int nfc_n;
#include "cut/nfc_add_file.inc"
static const char *name_of(int i, char *b, size_t n) {
    /* (300 names: two that differ only by case, the rest in order) */
    if (i == 7) snprintf(b, n, "TAG 0150.bin");
    else if (i == 8) snprintf(b, n, "tag 0150.bin");
    else snprintf(b, n, "Tag %04d.%s", i, i % 3 ? "bin" : "NFC");
    return b;
}
static void fill(int order) {
    static int at[300];
    for (int i = 0; i < 300; i++) at[i] = order == 1 ? 299 - i : i;
    if (order == 2) {
        unsigned seed = 12345;
        for (int i = 299; i > 0; i--) {
            seed = seed * 1103515245u + 12345u;
            const int j = (int)((seed >> 8) % (unsigned)(i + 1)), t = at[i];
            at[i] = at[j], at[j] = t;
        }
    }
    nfc_n = 0;
    add_file("dir", "key_retail.bin");
    add_file("dir", "notes.txt");
    for (int i = 0; i < 300; i++) {
        char b[64];
        add_file("dir", name_of(at[i], b, sizeof b));
    }
    add_file("dir", "KEY_other.BIN");
    qsort(nfc_files, (size_t)nfc_n, sizeof nfc_files[0], by_name);
}
int main(void) {
    static NfcFile first[NFC_MAX], all[300];
    int fails = 0;
    /* what the list should be: all 300 sorted, the first 256 */
    for (int i = 0; i < 300; i++) {
        char b[64];
        name_of(i, b, sizeof b);
        snprintf(all[i].name, sizeof all[i].name, "%.*s", (int)strlen(b) - 4, b);
    }
    qsort(all, 300, sizeof all[0], by_name);
    for (int order = 0; order < 3; order++) {
        fill(order);
        if (nfc_n != NFC_MAX) printf("FAIL order %d: %d listed\n", order, nfc_n), fails++;
        for (int i = 0; i < nfc_n && i < NFC_MAX; i++)
            if (strcmp(nfc_files[i].name, all[i].name)) {
                printf("FAIL order %d: place %d is \"%s\", not \"%s\"\n", order, i, nfc_files[i].name, all[i].name), fails++;
                break;
            }
        if (order == 0) memcpy(first, nfc_files, sizeof first);
        else
            for (int i = 0; i < NFC_MAX; i++)
                if (strcmp(first[i].name, nfc_files[i].name) || strcmp(first[i].path, nfc_files[i].path)) {
                    printf("FAIL order %d: place %d is another file than as sorted\n", order, i), fails++;
                    break;
                }
        for (int i = 0; i < nfc_n; i++)
            if (!strncmp(nfc_files[i].path, "dir", 3) && strstr(nfc_files[i].path, "key_")) printf("FAIL: a key file listed\n"), fails++;
    }
    return fails != 0;
}
