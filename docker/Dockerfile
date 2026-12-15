# Slim x86_64 Linux build host for QNX SDP 8.0 on macOS (incl. Apple Silicon via Rosetta).
# QNX SDP 8.0 host tools ship for Linux x86_64 only; the SDP itself lives on the Mac at
# ~/qnx800 (installed with QNX Software Center for macOS) and is bind-mounted in.
FROM --platform=linux/amd64 ubuntu:22.04

ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential make git python3 python3-pip ca-certificates \
      openssh-client sshpass rsync file bc cpio xz-utils less qemu-utils qemu-system-arm iproute2 net-tools \
    && rm -rf /var/lib/apt/lists/*

ARG USER_NAME=dev
ARG USER_ID=501
ARG GROUP_ID=20
RUN (getent group ${GROUP_ID} || groupadd --gid ${GROUP_ID} hostgrp) && \
    useradd --uid ${USER_ID} --gid ${GROUP_ID} --no-log-init --create-home -s /bin/bash ${USER_NAME}
USER ${USER_NAME}
WORKDIR /work
CMD ["/bin/bash"]
