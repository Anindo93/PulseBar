#!/bin/sh
# Downloads the two programs the setup includes into third_party/ and checks them against their known SHA-256.
set -e
cd "$(dirname "$0")/.."
mkdir -p third_party
cd third_party
curl -fL -o PawnIO_setup.exe https://github.com/namazso/PawnIO.Setup/releases/download/2.1.0/PawnIO_setup.exe
curl -fL -o headsetcontrol.exe https://github.com/Sapd/HeadsetControl/releases/download/4.3.0/headsetcontrol-windows-x86_64.exe
sha256sum -c - <<'SUMS'
a3a46226c5e2824f4cdd42be0eecbabfc672c86f7889710f5ab1e6ad385b47a0  PawnIO_setup.exe
e371da043710ddb8fc70af77f2ccad1cd03f8c6f49ba423e08764ad7a94a3c40  headsetcontrol.exe
SUMS
