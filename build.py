# SPDX-License-Identifier: GPL-3.0-only
"""Build a fresh Eurorack application and verify its load image."""
import hashlib, json, os, re, shutil, struct, subprocess, sys
from pathlib import Path

TARGET = 'LXR_V2_STM32F765_Eurorack'
BASE, END = 0x08008000, 0x080C0000
REGIONS = {'FLASH': (BASE, 992*1024), 'ITCM_RAM': (0, 16384),
           'DTCM': (0x20000000, 131072), 'RAM': (0x20020000, 393216)}
LD = 'STM32F765VGTX_FLASH.ld'

def check(ok, reason):
    if not ok:
        raise SystemExit('STOP: ' + reason)

def standard_splash(version):
    return version.replace(' Public Beta ', ' Public B')

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def validate(img):
    data = img.read_bytes()
    payload = data[16:]
    check(data[:8] == b'LXRERIMG' and data[13:16] == bytes(3), 'header')
    check(8 <= len(payload) <= END-BASE and len(payload)%4 == 0 and
          struct.unpack_from('<I',data,8)[0] == len(payload), 'payload length')
    check((sum(payload)+data[12])%256 == 255, 'checksum')
    sp, reset = struct.unpack_from('<II',payload)
    check(sp == 0x20080000 and reset & 1 and BASE <= reset-1 < BASE+len(payload), 'vectors')
    return payload, reset

def build(src, out, standard=False):
    for name in ('LXR_FIRMWARE_DIR','LXR_BOOTLOADER_DIR','LXR_BOOTLOADER_HEX','CMAKE_TOOLCHAIN_FILE'):
        check(not os.getenv(name), 'unset '+name)
    check(not out.exists(), 'choose a new build directory')
    for f,h in [(LD,'c52da818f885a82cb96f0f8deb5ce92e6448fd78cbb3eaa85b10b4f3ec98399d'),
                ('cmake/tools/mkimage.py','5c5b880dcda9097f355538f1f3156487b5584f7d1321c324cd3f5d0d41c14389')]:
        check(digest(src/f)==h, 'review changed safety input '+f)
    check(re.search(r'^#define\s+EURORACK_MODULE\s+1\s*$',(src/'Core/Inc/main.h').read_text(),re.M),'board')
    system=(src/'Core/Src/system_stm32f7xx.c').read_text()
    check(re.findall(r'^#define\s+VECT_TAB_OFFSET\s+(\w+)',system,re.M)==['0x8000']
          and not re.search(r'^\s*#define\s+VECT_TAB_SRAM',system,re.M)
          and 'SCB->VTOR = FLASH_BASE | VECT_TAB_OFFSET;' in system,'VTOR')
    arm=Path(os.environ['ARM_TOOLCHAIN_DIR']).resolve()
    def tool(name,*args):
        return subprocess.check_output([arm/('arm-none-eabi-'+name),*args],text=True)
    compiler=tool('gcc','--version').splitlines()[0]
    check('15.3.rel2' in compiler.lower(), 'review toolchain '+compiler)
    subprocess.run(['cmake','-G','Ninja','-S',src,'-B',out,'-DCMAKE_BUILD_TYPE=Release',
                    '-DARM_TOOLCHAIN_DIR='+str(arm),'-DLXR_CPU_PROFILE=ON','-DFREAKIT_CUSTOM_BUILD=OFF',
                    '-DFREAKIT_EURO_STANDARD='+('ON' if standard else 'OFF'),
                    '-DPython3_EXECUTABLE='+sys.executable],check=True)
    cache=dict(re.findall(r'^(\w+):\w+=(.*)$',(out/'CMakeCache.txt').read_text(),re.M))
    version=cache['CMAKE_PROJECT_VERSION']
    check(cache['FREAKIT_EURO_STANDARD']==('ON' if standard else 'OFF'),'edition')
    check(re.fullmatch(r'\d+\.\d+\.\d+\.\d+' if standard else r'\d+\.\d+\.\d+',version)
          and cache['CMAKE_PROJECT_NAME']==TARGET,'target/version')
    for key in ('BOOTLOADER_DIR','BOOTLOADER_HEX','STARTUP_KIT','DEMO_KIT','DEMO_SCENES','ITCM_OPT'):
        check(cache['LXR_'+key]=='','unexpected '+key)
    ninja=(out/'build.ninja').read_text()
    check('-DSTM32F765xx' in ninja and '-mcpu=cortex-m7' in ninja and
          str(src/LD) in ninja and 'flash_full' not in ninja and '-DVECT_TAB_SRAM' not in ninja,'link configuration')
    print('Preflight OK. STM32F765VG, application only, max payload',END-BASE,flush=True)
    subprocess.run(['cmake','--build',out,'--target',TARGET],check=True)
    elf=out/TARGET
    series,beta=version.rsplit('.',1)
    version=series+(' Public Beta ' if standard else ' beta ')+beta
    product='FREAKIT Eurorack' if standard else 'FREAKIT Euro'
    img=out/('LXRE_'+(product+' '+version).replace(' ','_')+'.img')
    payload,reset=validate(img)
    check(payload==(out/(TARGET+'.bin')).read_bytes() and (product+'\0').encode() in payload
          and version.encode()+b'\0' in payload,'BIN or splash')
    if standard:
        check((standard_splash(version) + '\0').encode() in payload and
              b'FREAKIT Eurorack %s diag=1' in payload, 'Standard splash and diagnostics')
    mapping=(out/(TARGET+'.map')).read_text()
    high={}
    for name,(start,size) in REGIONS.items():
        check(re.search(r'^'+name+r'\s+0x0*%x\s+0x0*%x\b'%(start,size),mapping,re.M),'map '+name)
        high[name]=start
    sections={}
    for m in re.finditer(r'^\s*\d+\s+(\S+)\s+(\w+)\s+(\w+)\s+(\w+)\s+(\w+)\s+2\*\*\d+\n +([^\n]*)',tool('objdump','-h',elf),re.M):
        name=m[1]
        size,vma,lma,offset=[int(x,16) for x in m.groups()[1:5]]
        if not size or 'ALLOC' not in m[6]:
            continue
        region=next((k for k,(a,n) in REGIONS.items() if a<=vma and vma+size<=a+n),None)
        check(region is not None,'VMA '+name)
        high[region]=max(high[region],vma+size)
        if 'LOAD' in m[6]:
            check(BASE<=lma and lma+size<=BASE+len(payload),'LMA '+name)
            check(elf.read_bytes()[offset:offset+size]==payload[lma-BASE:lma-BASE+size],'ELF '+name)
            sections[name]=[hex(vma),hex(lma),size]
    check({'.isr_vector','.text','.data','.dtcm','.itcm_text'}<=sections.keys() and
          sections['.isr_vector'][:2]==[hex(BASE)]*2 and
          max(int(a,16)+n for _,a,n in sections.values())==BASE+len(payload),'load span')
    check(re.search(r'^0*%x [WT] Reset_Handler$'%(reset-1),tool('nm',elf),re.M),'reset handler')
    for line in tool('readelf','-lW',elf).splitlines():
        fields=line.split()
        if fields and fields[0]=='LOAD' and int(fields[4],16):
            addr=int(fields[3],16)
            check(BASE<=addr and addr+int(fields[4],16)<=BASE+len(payload),'ELF segment')
    report=dict(version=version,compiler=compiler,target=TARGET,image=img.name,sha256=digest(img),
                file_bytes=img.stat().st_size,payload_bytes=len(payload),available_flash=END-BASE-len(payload),
                end_exclusive=hex(BASE+len(payload)),checksum=hex(img.read_bytes()[12]),sp='0x20080000',
                reset=hex(reset),sections_vma_lma_bytes=sections,
                static_free={k:a+n-high[k] for k,(a,n) in REGIONS.items() if k!='FLASH'},
                archive_members=sorted(set(re.findall(r'/([^/\s]+\.a\([^()\s]+\))',mapping))))
    if standard:
        report['edition']='Standard'
    (out/'verification.json').write_text(json.dumps(report,indent=2)+'\n')
    print(img.name,report['sha256'],report['static_free'])
    return img,version

if __name__=='__main__':
    if len(sys.argv)>3 or (len(sys.argv)==3 and sys.argv[2]!='--standard') or sys.argv[1:2]==['--standard']:
        raise SystemExit('build.py [OUTPUT_DIR [--standard]]')
    build(Path(__file__).resolve().parent,Path(sys.argv[1] if len(sys.argv)>1 else 'build').resolve(),
          standard=len(sys.argv)==3)
