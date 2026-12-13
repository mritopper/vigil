# Codelab: Developing for QNX 8.0 on an Apple Silicon Mac, with native-speed QEMU and your first resource manager

**Time:** about 60 minutes (most of it downloads) · **You need:** an M-series Mac, a free QNX Everywhere license · **You'll build:** a QNX 8.0 aarch64 virtual machine that boots in seconds under Apple's Hypervisor framework, plus a tiny resource manager, `/dev/hello`, that you write, cross-compile, deploy and test.

QNX SDP 8.0's host tools run on Linux x86_64 and Windows, not macOS. The usual workaround is an x86_64 Docker container for compiling. Running the target in that container is slow, though, because QEMU gets translated twice: once by Rosetta and once by QEMU's own software CPU. This codelab splits the work:

- **Compile** in an x86_64 Linux container (Rosetta, via Colima).
- **Run** QNX in native macOS QEMU with HVF, so the aarch64 guest runs directly on the M-series CPU.

---

## 1. Install the QNX SDP with QNX Software Center (10 min)

1. Request a QNX Everywhere license at qnx.com (non-commercial, free).
2. Install **QNX Software Center for macOS**, sign in, and activate your license. It is stored in `~/.qnx`.
3. **Add Installation → QNX SDP 8.0**, with the install directory set to `~/qnx800`.
4. Under the new installation's **Available** tab, add **QNX SDP Host Tools (Linux 64-bit)**.

Check the result: `ls ~/qnx800/qnxsdp-env.sh ~/qnx800/host/linux/x86_64/usr/bin/qcc` should print both paths.

## 2. A build container that actually runs on Apple Silicon (10 min)

If you have an older Intel build of Docker Desktop, or Homebrew under `/usr/local`, it runs under Rosetta and often can't start its VM. Use the native Homebrew in `/opt/homebrew` and Colima with Apple's Virtualization framework and Rosetta:

```bash
/opt/homebrew/bin/brew install colima docker qemu
colima start --vm-type vz --vz-rosetta --cpu 4 --memory 6 --disk 40
docker context use colima
docker run --rm --platform linux/amd64 ubuntu:22.04 uname -m      # -> x86_64
```

`--vz-rosetta` lets x86_64 Linux binaries run at near-native speed inside the VM. That's what makes the SDP's Linux host tools usable.

Create a small image with a user whose UID matches yours, so files you build are owned by you. A minimal `Dockerfile`:

```dockerfile
FROM --platform=linux/amd64 ubuntu:22.04
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential python3 openssh-client sshpass file bc cpio xz-utils && rm -rf /var/lib/apt/lists/*
ARG USER_ID=501
ARG GROUP_ID=20
RUN (getent group $GROUP_ID || groupadd -g $GROUP_ID hostgrp) && useradd -m -u $USER_ID -g $GROUP_ID dev
USER dev
WORKDIR /work
```

Then add a one-line wrapper, `qnxenv`, that runs any command with the SDP environment loaded:

```bash
#!/usr/bin/env bash
exec docker run --rm -it --platform linux/amd64 \
  -v "$HOME/qnx800:/home/dev/qnx800" -v "$HOME/.qnx:/home/dev/.qnx" -v "$PWD:/work" -w /work \
  qnx-build bash -lc 'source /home/dev/qnx800/qnxsdp-env.sh >/dev/null && "$@"' _ "$@"
```

```bash
docker build --platform linux/amd64 --build-arg USER_ID=$(id -u) --build-arg GROUP_ID=$(id -g) -t qnx-build .
chmod +x qnxenv && ./qnxenv qcc -V          # lists the gcc_nto* targets
```

`~/.qnx` is mounted too, because the license lives there.

## 3. Build a QNX 8.0 image for QEMU (5 min)

`mkqnximage` generates a complete bootable system: an IFS (image filesystem), plus system and data partitions. It runs in the container:

```bash
mkdir -p qnximage && cd qnximage
../qnxenv mkqnximage --type=qemu --arch=aarch64le --hostname=qnx --build
ls output/
```

Options you pass are saved in `local/options`. Later runs only need the options you're changing. `mkqnximage --options` shows the current set.

## 4. Boot it with native QEMU + HVF (2 min)

Point the Mac's own `qemu-system-aarch64` at the IFS and disk in `output/`. Check `ls output` for the exact file names your SDP version produces.

```bash
qemu-system-aarch64 \
  -machine virt,gic-version=3 -accel hvf -cpu host -smp 4 -m 1G \
  -kernel output/<ifs file> \
  -drive file=output/<disk file>,if=none,id=d0,format=raw -device virtio-blk-device,drive=d0 \
  -netdev user,id=n0,hostfwd=tcp::2222-:22,hostfwd=tcp::8080-:8080 -device virtio-net-device,netdev=n0 \
  -nographic
```

- **`-accel hvf -cpu host`** runs guest code directly on the M-series cores. Compare boot time with `-accel tcg -cpu cortex-a57`.
- **User-mode networking with `hostfwd`** needs no root, bridge or tap. `ssh -p 2222 root@localhost` reaches the guest. The default image is a development image: password `root`, root ssh allowed. Never ship it.
- To exit QEMU, press `Ctrl-a x`.

## 5. Write a resource manager: `/dev/hello` (15 min)

On QNX almost every device or service is a user-space process that **registers a path** with the process manager. Clients use ordinary `open`/`read`/`write`, which the kernel turns into messages to your process. Save this as `hello.c`:

```c
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>

static char greeting[64] = "hello from QNX\n";
static resmgr_connect_funcs_t cf;
static resmgr_io_funcs_t iof;
static iofunc_attr_t attr;

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
    int st = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (st != EOK) return st;
    size_t len = strlen(greeting), off = ocb->offset;
    size_t n = off < len ? len - off : 0;
    if (n > msg->i.nbytes) n = msg->i.nbytes;
    ocb->offset += n;
    MsgReply(ctp->rcvid, n, greeting + off, n);        /* reply with the data directly */
    return _RESMGR_NOREPLY;
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb) {
    int st = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (st != EOK) return st;
    size_t n = _IO_WRITE_GET_NBYTES(msg);
    if (n >= sizeof greeting) n = sizeof greeting - 1;
    resmgr_msgread(ctp, greeting, n, sizeof msg->i);   /* payload follows the header */
    greeting[n] = 0;
    _IO_SET_WRITE_NBYTES(ctp, n);
    return EOK;
}

int main(void) {
    dispatch_t *dpp = dispatch_create();
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.read = io_read;
    iof.write = io_write;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);

    resmgr_attr_t ra = { .nparts_max = 1, .msg_max_size = 2048 };
    if (resmgr_attach(dpp, &ra, "/dev/hello", _FTYPE_ANY, 0, &cf, &iof, &attr) == -1) {
        perror("resmgr_attach"); return 1;
    }
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) { ctp = dispatch_block(ctp); dispatch_handler(ctp); }
}
```

Cross-compile in the container and copy the binary to the running guest:

```bash
./qnxenv qcc -Vgcc_ntoaarch64le -o hello hello.c
scp -P 2222 hello root@localhost:/data/home/root/ 2>/dev/null || scp -P 2222 hello root@localhost:/tmp/
```

Try it on the target:

```bash
ssh -p 2222 root@localhost
./hello &                                  # registers /dev/hello (root is needed to attach a path)
cat /dev/hello                             # -> hello from QNX
echo "QNX on a Mac, at native speed" > /dev/hello
cat /dev/hello
ls -l /dev/hello; pidin -p hello           # it's just a process; slay it and the path disappears
```

What's happening:

- `cat` calls `open("/dev/hello")`. The process manager resolves the path to your process's channel.
- Each `read()` becomes an `_IO_READ` message, and `dispatch_handler` routes it to `io_read`.
- Your `MsgReply` unblocks `cat` with the data. The `iofunc_*` defaults handle `stat`, permissions and `close`.

If your driver crashes, it's a single process restarting, not a kernel panic.

## 6. Bake it into the image at boot (5 min)

Add `mkqnximage` *snippets* in `qnximage/local/snippets/`:

```bash
# data_files.custom: files for the /data partition (mkqnx6fsimg buildfile syntax)
echo "[uid=0 gid=0 perms=0755] hello=/work/hello" > qnximage/local/snippets/data_files.custom
# post_start.custom: ksh commands run at the end of boot
echo "/data/hello &" > qnximage/local/snippets/post_start.custom
cd qnximage && ../qnxenv mkqnximage --build
```

Reboot QEMU. `/dev/hello` is there before you log in.

## Where to go next

- Give your resource manager a timer: `timer_create` with a `SIGEV_PULSE` event, plus `pulse_attach`, makes a periodic sampling driver. Park blocked readers and reply when data arrives. [Vigil's `vitalsd`](../qnx/vitalsd.c) does this at 250 Hz.
- Separate critical and non-critical work using priorities above 63 and `procmgr_ability(... PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK ...)`. [Vigil's `copilot.c`](../qnx/copilot.c) shows how.

## Troubleshooting

- **`docker: Cannot connect to the Docker daemon`**: run `colima start` and `docker context use colima`.
- **`qcc: license not found`**: check that `~/.qnx` is mounted and the license is activated in QNX Software Center.
- **QEMU says `hvf` is not supported**: you're running an Intel (`/usr/local`) QEMU under Rosetta. Use `/opt/homebrew/bin/qemu-system-aarch64`.
- **No network in the guest**: check that the image uses a virtio-net driver. Look at `ifconfig` in the guest, or try `-device virtio-net-pci`.
