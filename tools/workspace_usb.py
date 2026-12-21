"""S3 factory-only USB app update. Preserve NVS, partition table and LittleFS."""
import argparse
import pathlib
import subprocess
import sys
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('operation', choices=['inspect','upgrade','rollback'])
parser.add_argument('--port', required=True)
parser.add_argument('--build',type=pathlib.Path, default=pathlib.Path('firmware/s3/build'))
parser.add_argument('--backup',type=pathlib.Path)
args = parser.parse_args()
if not args.backup and args.operation!='inspect':
    parser.error('upgrade requires a NEW backup path, rollback requires the previous backup')

def serial(*options):
    subprocess.run([sys.executable,'-m','esptool','--chip','esp32s3','--port',args.port,*options],check=True)

table=(args.build/'partition_table/partition-table.bin').read_bytes()
if len(table)!=3072 or table[64:68]!=bytes.fromhex('aa500000') or table[68:76]!=bytes.fromhex('0000020000004000'):
    raise SystemExit('unsupported build partition layout')
with tempfile.TemporaryDirectory() as directory:
    check=pathlib.Path(directory)/'partition.bin'
    serial('read_flash','0x8000',str(len(table)),check)
    if check.read_bytes()!=table:
        raise SystemExit('partition mismatch, no write performed')
    if args.operation=='inspect':
        print('S3 factory layout matches')
        sys.exit()
    if args.operation=='upgrade':
        prior=pathlib.Path(directory)/'previous.bin'
        serial('read_flash','0x20000','0x400000',prior)
        if prior.stat().st_size!=0x400000 or prior.read_bytes()[:1]!=b'\xe9':
            raise SystemExit('cannot verify previous plaintext image')
        with args.backup.open('xb') as f:
            f.write(prior.read_bytes())
        source=args.build/'website_s3_native.bin'
    else:
        source=args.backup
    if not 0<source.stat().st_size<=0x400000 or source.read_bytes()[:1]!=b'\xe9':
        raise SystemExit('invalid application')
    subprocess.run([sys.executable,'-m','esptool','--chip','esp32s3','image_info',source],check=True)
    serial('write_flash','0x20000',source)
    serial('verify_flash','0x20000',source)
