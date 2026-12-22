# The build environment for the libultra N64 backend, made from a clone of
# n64sdkmod (https://github.com/ModernN64SDKArchives/n64sdkmod), which is
# the build context: its compiler packages and the SDK's files.
# ports/n64/libultra/build.sh builds it. Nothing from the SDK goes in this repo.
FROM ubuntu:22.04
RUN apt-get update && apt-get -y install --no-install-recommends \
        make python3 cpp ca-certificates && apt-get clean
COPY loose-debs/binutils-mips-n64_2.39-3-1_amd64.deb \
     loose-debs/gcc-mips-n64_12.2.0-3-1_amd64.deb \
     loose-debs/newlib-mips-n64_4.3.0.20230120-5-1_amd64.deb /tmp/
RUN dpkg -i /tmp/*.deb && rm /tmp/*.deb
COPY packages/n64sdk-common/usr /usr
COPY packages/n64sdk/usr /usr
COPY packages/makemask/usr /usr
ENV PATH=/opt/crashsdk/bin:${PATH} \
    N64_LIBGCCDIR=/opt/crashsdk/lib/gcc/mips64-elf/12.2.0
