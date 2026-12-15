/* gateway — serves the Vigil bedside dashboard over HTTP/SSE (port 8080).
 * Priority 12: above the AI, far below the safety path. Reads waveforms as just another
 * client of /dev/vitals/ecg; sends control requests to the sentinel by QNX message passing. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include <sys/utsname.h>
#include "vigil_qnx.h"
#include "../core/http.h"

static http_ctx_t H;
static int sen_coid = -1;
static pthread_mutex_t sen_mx = PTHREAD_MUTEX_INITIALIZER;

static void *reader(void *arg) {
    (void)arg;
    vitals_sample_t buf[64];
    for (;;) {
        int fd;
        while ((fd = open(VITALS_DEV_ECG, O_RDONLY)) == -1) usleep(5000);
        ssize_t n;
        while ((n = read(fd, buf, sizeof buf)) > 0)
            for (int i = 0; i < (int)(n / (ssize_t)sizeof buf[0]); i++) http_push_sample(&H, &buf[i]);
        close(fd);
    }
    return NULL;
}

static int sen_cmd(int cmd, int arg) {
    pthread_mutex_lock(&sen_mx);
    if (sen_coid == -1) sen_coid = sentinel_connect();
    sen_msg_t m = { SEN_MSG_CMD, (uint16_t)cmd, arg };
    int rc = sen_coid == -1 ? -1 : MsgSend(sen_coid, &m, sizeof m, NULL, 0);
    if (rc == -1) { if (sen_coid != -1) name_close(sen_coid); sen_coid = -1; }
    pthread_mutex_unlock(&sen_mx);
    return rc == -1 ? -1 : 0;
}

static int command(const char *name, const char *v) {
    if (!strcmp(name, "scenario")) {
        int fd = open(VITALS_DEV_CTL, O_WRONLY);
        if (fd == -1) return -1;
        ssize_t w = write(fd, v, strlen(v));
        close(fd);
        return w < 0 ? -1 : 0;
    }
    if (!strcmp(name, "chaos")) {
        for (int i = 0; i < CHAOS_N; i++) if (!strcmp(v, chaos_name[i])) return sen_cmd(SEN_CMD_CHAOS, i);
        return -1;
    }
    if (!strcmp(name, "naive")) return sen_cmd(SEN_CMD_NAIVE, atoi(v));
    if (!strcmp(name, "killdriver")) return sen_cmd(SEN_CMD_KILL_DRIVER, 0);
    if (!strcmp(name, "reset")) return sen_cmd(SEN_CMD_RESET_STATS, 0);
    return -1;
}

int main(int argc, char **argv) {
    vigil_state_t *st = NULL;
    for (int i = 0; i < 100 && !(st = vigil_state_map(0)); i++) usleep(20000);
    if (!st) { perror("gateway: shm"); return 1; }
    static char plat[96];
    struct utsname u;
    const char *env = getenv("VIGIL_PLATFORM");
    if (env) snprintf(plat, sizeof plat, "%s", env);
    else if (uname(&u) == 0) snprintf(plat, sizeof plat, "%s %s %s", u.sysname, u.release, u.machine);
    H.st = st;
    H.webdir = argc > 1 ? argv[1] : "/data/vigil/web";
    H.command = command;
    H.platform = plat;
    pthread_t t;
    pthread_create(&t, NULL, reader, NULL);
    printf("gateway: dashboard on http://<target-ip>:8080/ (web root %s)\n", H.webdir);
    fflush(stdout);
    return http_serve(&H, 8080);
}
