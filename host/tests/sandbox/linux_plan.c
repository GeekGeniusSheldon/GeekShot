/* host/sandbox_plan.h, the Linux sandbox's decisions with no kernel call: HOS_SANDBOX's values, what each Landlock ABI
   handles and what it says stays open (with the private folders too), the scripts' gate and the held reason, a restart's
   reading of mountinfo, and the seccomp filter run by a BPF interpreter of this check's on x86-64's and aarch64's numbers. */
#include "sandbox_plan.h"
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
enum { X86_64 = (int)0xC000003E, AARCH64 = (int)0xC00000B7, I386 = 0x40000003 };
#define ALLOW 0x7FFF0000u
#define ERRNO 0x00050000u
enum { EPERM_ = 1, EACCES_ = 13, ENOSYS_ = 38 };

static unsigned bpf_run(const SbxBpf *p, int n, unsigned arch, int nr, uint64_t arg0) {   /* (as seccomp runs it) */
    uint32_t data[16] = {0};
    data[0] = (uint32_t)nr, data[1] = arch, data[4] = (uint32_t)arg0, data[5] = (uint32_t)(arg0 >> 32);
    uint32_t a = 0;
    for (int pc = 0, steps = 0; pc >= 0 && pc < n && steps < 1000; steps++) {
        const SbxBpf in = p[pc];
        if (in.code == 0x20) { if (in.k % 4 || in.k >= 64) return 1; a = data[in.k / 4], pc++; }
        else if (in.code == 0x54) a &= in.k, pc++;
        else if (in.code == 0x15) pc += 1 + (a == in.k ? in.jt : in.jf);
        else if (in.code == 0x35) pc += 1 + (a >= in.k ? in.jt : in.jf);
        else if (in.code == 0x06) return in.k;
        else return 2;
    }
    return 3;   /* (off its end or a loop) */
}
static int has(const SbxAbiPlan *p, const char *what) {
    for (int i = 0; sbx_abi_open(p, i); i++) if (strstr(sbx_abi_open(p, i), what)) return 1;
    return 0;
}
static char why_text[2048];
static const char *why(int status, int err, int apparmor, int clone, long maxns, int flatpak, int threads) {
    SbxPrivate p;
    memset(&p, 0, sizeof p);
    p.status = status, p.err = err, p.apparmor_restrict = apparmor, p.userns_clone = clone, p.max_userns = maxns;
    p.flatpak = flatpak, p.threads = threads, p.step = "tmpfs on /run", p.exe = "/home/p/Games/Longshot/bin/longshot";
    sbx_private_why(&p, 7, why_text, sizeof why_text);
    return why_text;
}

int main(void) {
    static const struct { const char *v; int mode; } modes[] = {{"", 0}, {"1", 1}, {"0", 0}, {"off", 0}, {"OFF", 0}, {"false", 0},
        {"no", 0}, {"strict", 2}, {"STRICT", 2}, {"yes", 1}, {"on", 1}, {"2", 0}, {"a-very-long-value-indeed", 0}};
    CHECK(sbx_mode_of(NULL) == 0);
    for (unsigned i = 0; i < sizeof modes / sizeof *modes; i++) CHECK(sbx_mode_of(modes[i].v) == modes[i].mode);
    CHECK(!sbx_should_confine(0) && sbx_should_confine(1) && sbx_should_confine(2));

    for (int abi = -1; abi <= 11; abi++) {
        const SbxAbiPlan p = sbx_abi_plan(abi), q = sbx_abi_plan_for(abi, 1);
        if (abi <= 0) CHECK(!p.abi && !p.fs && !p.net && !p.scoped && !p.restrict_flags);
        if (abi == 1) CHECK(p.fs == (1u << 13) - 1);
        if (abi >= 1) {
            CHECK(p.abi == (abi < 9 ? abi : 9));
            CHECK(!!(p.fs & (1u << 13)) == (abi >= 2) && !!(p.fs & (1u << 14)) == (abi >= 3) && !!(p.fs & (1u << 15)) == (abi >= 5));
            CHECK((p.net == 3) == (abi >= 4) && (p.net == 0) == (abi < 4));
            CHECK(!!(p.scoped & 2) == (abi >= 6) && !!(p.scoped & 1) == (abi >= 9) && !!(p.fs & (1u << 16)) == (abi >= 9));
            CHECK((p.restrict_flags == 8) == (abi >= 8) && (p.restrict_flags == 0) == (abi < 8));
        }
        if (abi >= 0) {
            CHECK(has(&p, "session bus") == (abi < 9) && has(&p, "ioctls") == (abi < 5) && has(&p, "TCP") == (abi < 4));
            CHECK(has(&p, "XTEST") && has(&p, "PulseAudio") && has(&p, "PipeWire") && has(&p, "GPU"));
        }
        if (abi == 0) CHECK(has(&p, "Landlock is not in this kernel"));
        CHECK(q.fs == p.fs && q.private_folders == (abi >= 1 && abi < 9));   /* (the private folders: a plan's below 9) */
        CHECK(!!(q.scoped & 1) == (abi >= 6) && !!(q.scoped & 2) == (abi >= 6));
        if (abi >= 1 && abi < 9) CHECK(!has(&q, "session bus") && has(&q, "private folders do not hide") && has(&q, "abstract UNIX sockets") == (abi < 6));
        for (int fs = 0; fs < 2; fs++)
            for (int net = 0; net < 2; net++)
                for (int pf = 0; pf < 2; pf++) CHECK(sbx_lets_scripts(fs, net, abi, pf) == (fs && net && (abi >= 9 || (abi >= 1 && pf))));
    }

    enum { USERNS = 6, STEP = 7, THREADS = 5, BUS_ELSEWHERE = 2, BUS_ABSTRACT = 3, ROOT = 4, RESTART = 10 };
    const char *t = why(USERNS, 1, 1, -1, -1, 0, 0);
    CHECK(strstr(t, "AppArmor") && strstr(t, "apparmor_restrict_unprivileged_userns") && strstr(t, "userns,") && strstr(t, "/home/p/Games/Longshot/bin/longshot"));
    CHECK(strstr(why(STEP, 1, 1, -1, -1, 0, 0), "AppArmor"));
    CHECK(strstr(why(USERNS, 1, -1, 0, -1, 0, 0), "kernel.unprivileged_userns_clone=1"));
    CHECK(strstr(why(USERNS, 28, -1, -1, 0, 0, 0), "user.max_user_namespaces"));
    CHECK(strstr(why(USERNS, 1, 1, -1, -1, 1, 0), "Flatpak"));
    CHECK(strstr(why(THREADS, 1, -1, -1, -1, 0, 3), "3 threads"));
    CHECK(strstr(why(BUS_ELSEWHERE, 1, -1, -1, -1, 0, 0), "DBUS_SESSION_BUS_ADDRESS") && strstr(why(BUS_ABSTRACT, 1, -1, -1, -1, 0, 0), "abstract"));
    CHECK(strstr(why(ROOT, 1, -1, -1, -1, 0, 0), "root") && strstr(why(RESTART, 1, -1, -1, -1, 0, 0), "restart"));
    t = why(STEP, 5, -1, -1, -1, 0, 0);
    CHECK(strstr(t, "tmpfs on /run") && strstr(t, "left as it was"));
    static const int held[] = {USERNS, STEP, THREADS, BUS_ELSEWHERE};
    for (int i = 0; i < 4; i++) {
        t = why(held[i], 1, 1, -1, -1, 0, 0);
        CHECK(!strncmp(t, "a player's script mod is held", 29) && strstr(t, "ABI 9 (kernel 7.1)") && strstr(t, "HOS_SANDBOX=0"));
    }

    static const char info[] = "22 1 0:21 / /run rw,nosuid,nodev shared:5 - tmpfs tmpfs rw,mode=755\n"
                               "23 1 0:22 / /tmp rw shared:6 - tmpfs tmpfs rw\n"
                               "90 22 0:50 / /run rw,nosuid,nodev - tmpfs longshot-private rw,mode=755,uid=1000\n"
                               "91 23 0:51 / /tmp rw - tmpfs longshot-private rw\n"
                               "92 91 0:52 / /tmp rw - tmpfs other rw\n"
                               "93 1 0:53 / /mnt/with\\040space rw - tmpfs longshot-private rw\n"
                               "94 1 0:54 / /srv rw - ext4 longshot-private rw\n";
    CHECK(sbx_mountinfo_private(info, "/run") == 1 && sbx_mountinfo_private(info, "/tmp") == 0);   /* (on top only) */
    CHECK(sbx_mountinfo_private(info, "/mnt/with space") == 1 && sbx_mountinfo_private(info, "/srv") == 0 && sbx_mountinfo_private(info, "/opt") == 0);

    static const struct { int arch, socket, clone, unshare, calls[12], truncate; } a[2] = {
        /* (setns userfaultfd keyctl add_key request_key perf_event_open bpf ptrace execve execveat process_vm_readv/writev) */
        {X86_64, 41, 56, 272, {308, 323, 250, 248, 249, 298, 321, 101, 59, 322, 310, 311}, 76},
        {AARCH64, 198, 220, 97, {268, 282, 219, 217, 218, 241, 280, 117, 221, 281, 270, 271}, 45}};
    SbxBpf p[64], c[64], t3[64];
    for (int k = 0; k < 2; k++) {
        const unsigned arch = (unsigned)a[k].arch;
        const int n = sbx_seccomp_build_for(arch, p, 64, 0, 0);
        CHECK(n > 6 && sbx_seccomp_build(arch, p, 4) == 0);
        sbx_seccomp_build_for(arch, p, 64, 0, 0);
        static const int ok_families[] = {1, 16}, no_families[] = {2, 10, 17, 31, 40, 0};
        for (int i = 0; i < 2; i++) CHECK(bpf_run(p, n, arch, a[k].socket, ok_families[i]) == ALLOW);
        for (int i = 0; i < 6; i++) CHECK(bpf_run(p, n, arch, a[k].socket, no_families[i]) == (ERRNO | EACCES_));
        CHECK(bpf_run(p, n, arch, a[k].socket, (1ull << 32) | 2) == (ERRNO | EACCES_));
        CHECK(bpf_run(p, n, arch, 425, 0) == (ERRNO | ENOSYS_) && bpf_run(p, n, arch, 435, 0) == (ERRNO | ENOSYS_));   /* (io_uring, clone3) */
        static const int fine[] = {0, 1, 3, 42, 57, 60, 202};
        for (int i = 0; i < 7; i++) CHECK(bpf_run(p, n, arch, fine[i], 2) == ALLOW);
        static const unsigned threads[] = {17, 0x3D0F00, 0x100 | 0x4000 | 17};
        for (int i = 0; i < 3; i++) CHECK(bpf_run(p, n, arch, a[k].clone, threads[i]) == ALLOW);
        static const unsigned ns[] = {0x20000, 0x2000000, 0x4000000, 0x8000000, 0x10000000, 0x20000000, 0x40000000};
        for (int i = 0; i < 7; i++)
            CHECK(bpf_run(p, n, arch, a[k].clone, 17 | ns[i]) == (ERRNO | EPERM_) && bpf_run(p, n, arch, a[k].unshare, ns[i]) == (ERRNO | EPERM_));
        CHECK(bpf_run(p, n, arch, a[k].unshare, 0x80) == (ERRNO | EPERM_) && bpf_run(p, n, arch, a[k].unshare, 0x200 | 0x400) == ALLOW);
        CHECK(bpf_run(p, n, arch, a[k].clone, (1ull << 32) | 17) == ALLOW);
        for (int i = 0; i < 12; i++) CHECK(bpf_run(p, n, arch, a[k].calls[i], 0) == (ERRNO | EPERM_));
        CHECK(bpf_run(p, n, I386, 102, 2) == (ERRNO | ENOSYS_) && bpf_run(p, n, I386, 359, 2) == (ERRNO | ENOSYS_));
        if (arch == (unsigned)X86_64) CHECK(bpf_run(p, n, arch, 0x40000000 | 41, 2) == (ERRNO | ENOSYS_));
        CHECK(bpf_run(p, n, arch, a[k].truncate, 0) == ALLOW);
        const int n3 = sbx_seccomp_build_for(arch, t3, 64, 1, 0);   /* (below ABI 3: truncate by path refused) */
        CHECK(bpf_run(t3, n3, arch, a[k].truncate, 0) == (ERRNO | EACCES_) && bpf_run(t3, n3, arch, a[k].socket, 1) == ALLOW &&
              bpf_run(t3, n3, arch, a[k].calls[8], 0) == (ERRNO | EPERM_));
        const int nc = sbx_seccomp_build_for(arch, c, 64, 0, 1);   /* (confined by the builder: netlink refused) */
        CHECK(bpf_run(c, nc, arch, a[k].socket, 16) == (ERRNO | EACCES_) && bpf_run(c, nc, arch, a[k].socket, 1) == ALLOW);
    }
    CHECK(sbx_seccomp_build_for(I386, p, 64, 0, 0) == 0);
    return LS_DONE();
}
