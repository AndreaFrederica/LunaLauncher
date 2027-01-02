#!/usr/bin/env bash
# MSYS2 shell, NDK clang and OpenSSL's Unix Makefile generator.
set -eu
export PATH="$(/usr/bin/cygpath -u "$NDK_HOME")/toolchains/llvm/prebuilt/windows-x86_64/bin:/usr/bin"
mkdir -p android/build
cd android/build
version=3.5.10
archive="openssl-$version.tar.gz"
if [ ! -f "$archive" ]; then
    curl -fL "https://github.com/openssl/openssl/releases/download/openssl-$version/$archive" -o "$archive.part"
    mv "$archive.part" "$archive"
fi
echo "809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03  $archive" | sha256sum -c -
tar -xzf "$archive"
for abi in "$@"; do
    case $abi in
        x86_64) target=linux-x86_64; triple=x86_64-linux-android;;
        arm64-v8a) target=linux-aarch64; triple=aarch64-linux-android;;
        *) exit 2;;
    esac
    mkdir -p "tls/$abi"
    (
        cd "tls/$abi"
        export CC="clang --target=${triple}26" AR=llvm-ar RANLIB=llvm-ranlib
        perl ../../openssl-$version/Configure "$target" shared no-tests no-apps no-docs no-module -Wl,-z,max-page-size=16384
        # Android requires .so at the end of both the filename and SONAME.
        sed -i 's/libcrypto\.so\.3/libcrypto_3.so/g;s/libssl\.so\.3/libssl_3.so/g' Makefile
        # Put the object list in a clang response file to fit Windows command lines.
        # Leave make variables in the recipe for expansion by GNU make.
        perl -0777 -i -pe '
            s{(-o libcrypto_3\.so -Wl,--version-script=libcrypto\.ld )\\\n(.*?)\$\(LIB_EX_LIBS\)}{
                my ($head, $args) = ($1, $2);
                $args =~ s/\\\n/ /g;
                open my $rsp, ">", "crypto.rsp" or die $!;
                print $rsp $args;
                close $rsp or die $!;
                $head . "\@crypto.rsp \$(LIB_EX_LIBS)"
            }se or die "Unexpected OpenSSL link recipe";
        ' Makefile
        make -j"${LUNA_ANDROID_JOBS:-6}" build_generated
        make -j"${LUNA_ANDROID_JOBS:-6}" libssl.so
    )
done
