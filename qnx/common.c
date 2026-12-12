#include "vigil_qnx.h"
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/dispatch.h>

vigil_state_t *vigil_state_map(int create) {
    int fd = shm_open(VIGIL_SHM_NAME, create ? (O_RDWR | O_CREAT) : O_RDWR, 0666);
    if (fd < 0) return NULL;
    if (create && ftruncate(fd, sizeof(vigil_state_t)) < 0) { close(fd); return NULL; }
    void *p = mmap(NULL, sizeof(vigil_state_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    return p == MAP_FAILED ? NULL : (vigil_state_t *)p;
}

int sentinel_connect(void) {
    for (int i = 0; i < 50; i++) {
        int coid = name_open(SENTINEL_NAME, 0);
        if (coid != -1) return coid;
        usleep(20000);
    }
    return -1;
}
