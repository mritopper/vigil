# Codelab: Run QNX 8.0 on an Apple Silicon Mac and write your first resource manager

**You need:** an M-series Mac, about 10 GB of disk space and a free QNX license.
**You'll build:** a QNX 8.0 aarch64 virtual machine, and `/dev/hello`, a small resource manager you write, cross-compile and run on it.

The QNX SDP 8.0 tools run on Linux x86_64 and Windows, not macOS. So we'll split the work:

- **Compile** in an x86_64 Linux container.
- **Run** QNX in QEMU, installed directly on the Mac.

Tested in December 2026 with SDP 8.0, QNX Software Center 2.0.4, QEMU 11.1.4 and macOS 15.

## 1. Get a license

1. Create a myQNX account at [qnx.com](https://www.qnx.com/account/login.html).
2. Open **http://www.qnx.com/products/everywhere/** and request the non-commercial license. If the page acts as if you're logged out, check that the address starts with `http://`. In my testing the `https://` version didn't see the login.
3. In the [License Manager](https://www.qnx.com/account/dashboard/), click **Accept License**. Then click **Users → Deploy**, enter your own email and save. Downloads stay locked until you do this.
4. Download **QNX Software Center, Linux Hosts** from the [download page](https://www.qnx.com/download/group.html?programid=29178).

## 2. Make a Linux build container

```bash
brew install colima docker qemu
colima start --vm-type vz --vz-rosetta --cpu 4 --memory 6 --disk 40
```

Use an Apple Silicon Homebrew (`/opt/homebrew`). `--vz-rosetta` lets the x86_64 tools run through Rosetta instead of slow emulation.

Build the image from [`docker/Dockerfile`](../docker/Dockerfile) in this repo:

```bash
docker build --platform linux/amd64 -t vigil-qnx-build --build-arg USER_ID=$(id -u) --build-arg GROUP_ID=$(id -g) docker
```

## 3. Install the SDP from the command line

Put the installer in `~/qnx-install`, then start a shell in the container. Keep the hostname and MAC address the same every time, so the container always looks like the same machine to the license system.

```bash
mkdir -p ~/qnx800 ~/.qnx ~/qnx-install
docker run --rm -it --platform linux/amd64 --hostname qnx-build --mac-address 02:42:ac:11:00:42 \
  -v ~/qnx-install:/home/dev/qnx-install -v ~/qnx800:/home/dev/qnx800 -v ~/.qnx:/home/dev/.qnx \
  vigil-qnx-build bash
```

Inside the container:

```bash
cd ~/qnx-install
bash ./qnx-setup-2.0.4-*-linux.run disable-auto-start ~/qnx-install/qsc   # read and accept the license
read -r -p "myQNX email: " U; read -r -s -p "Password: " P
qsc() { ~/qnx-install/qsc/qnxsoftwarecenter/qnxsoftwarecenter_clt -myqnx.user "$U" -myqnx.password "$P" "$@"; }
qsc -syncLicenseKeys                       # fetch your license
qsc -listLicenseKeys                       # if it says the key isn't activated:
qsc -addLicenseKey <your key>
qsc -mirrorBaseline qnx800
qsc -installBaseline com.qnx.qnx800 -destination ~/qnx800
for p in host.mkqnximage target.driver.virtio target.qemuvirt; do
  qsc -destination ~/qnx800 -installPackage com.qnx.qnx800.$p
done
```

The base install is several gigabytes. `target.qemuvirt` is easy to miss: it contains `startup-qemu-virt`, and without it the image build stops with *"Host file 'startup-qemu-virt' not available"*.

## 4. Build and boot QNX

Back on the Mac, [`tools/qnxenv`](../tools/qnxenv) runs any command in the container with the SDP loaded. It mounts this repo at `/work`.

```bash
tools/qnxenv bash -c 'mkdir -p build/hello && cd build/hello && mkqnximage --noprompt --type=qemu --arch=aarch64le --hostname=hello --build'
```

`mkqnximage` writes a boot image (`output/ifs.bin`) and a disk (`output/disk-qemu`). Boot them with the same machine and devices its own launcher uses, but with user-mode networking, which needs no root and works on macOS:

```bash
cd build/hello
qemu-system-aarch64 -machine virt-7.2 -accel tcg,thread=multi -cpu cortex-a76 -smp 2 -m 1G \
  -kernel output/ifs.bin \
  -drive file=output/disk-qemu,if=none,id=d0,format=raw -device virtio-blk-device,drive=d0 \
  -netdev user,id=n0,hostfwd=tcp::2223-:22 -device virtio-net-device,netdev=n0 \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-device,rng=rng0 -nographic
```

Keep the devices in this order, because the image expects the disk and random-number device at fixed addresses. Boot takes about 20 seconds. Press `Ctrl-a` then `x` to quit.

**Why not `-accel hvf`?** Apple's accelerator would be faster, but it needs the GICv3 interrupt controller, and QNX's startup code stops there with an assertion in `gic_v3.c`.

## 5. Write `/dev/hello`

On QNX, most drivers and services are ordinary processes that **register a path**. Clients use `open`, `read` and `write`, and the kernel delivers those calls as messages. Save this as `build/hello/hello.c`:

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

Compile it, copy it over and log in (the development image's root password is `root`; never ship an image like this):

```bash
tools/qnxenv qcc -Vgcc_ntoaarch64le -o build/hello/hello build/hello/hello.c
scp -P 2223 build/hello/hello root@localhost:/data/home/root/
ssh -p 2223 root@localhost
```

On QNX:

```bash
/data/home/root/hello &
cat /dev/hello                       # hello from QNX
echo "QNX on a Mac" > /dev/hello
cat /dev/hello                       # QNX on a Mac
pidin -p hello                       # it's just a process
slay hello                           # stop it, and the path disappears
```

What happened:

- `open("/dev/hello")` was resolved to your process.
- Each `read()` arrived as an `_IO_READ` message, and `dispatch_handler` passed it to `io_read`.
- `MsgReply` unblocked `cat` with the data. The `iofunc_*` defaults handled permissions, `stat` and `close`.

If this driver crashes, the kernel keeps running and you restart one process.

## 6. Start it at boot

`mkqnximage` reads *snippets* from `local/snippets`. From the repo root:

```bash
echo '[uid=0 gid=0 perms=0755] hello=/work/build/hello/hello' > build/hello/local/snippets/data_files.custom
echo '/data/hello &' > build/hello/local/snippets/post_start.custom
tools/qnxenv bash -c 'cd build/hello && mkqnximage --build'
```

Quit QEMU, boot again, and `/dev/hello` is there when you log in.

## Where to go next

- **Periodic data:** use `timer_create` with a pulse, park blocked readers, and reply when data arrives. [`qnx/vitalsd.c`](../qnx/vitalsd.c) does this at 250 Hz.
- **Mixing critical and untrusted code:** run critical work above priority 63 and take abilities away from the rest with `procmgr_ability`. See [`qnx/copilot.c`](../qnx/copilot.c).

## Troubleshooting

| Problem | Fix |
|---|---|
| "License key is not activated" | Run `-addLicenseKey` with the key shown by `-listLicenseKeys`. |
| Install sits at "Installing com.qnx.qnx800" without downloading | Pass your myQNX login on that command too. Every download needs it. |
| `HVF does not support GICv2 emulation` | Use `-accel tcg`, as above. |
| `Cannot connect to the Docker daemon` | Run `colima start`, then `docker context use colima`. |
