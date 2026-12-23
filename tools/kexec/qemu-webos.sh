#!/bin/bash
# Run programs from an untouched webOS 26 root image (LG's own C library) on a kernel in QEMU.
#   KERNEL=<Image> BUSYBOX=<static arm64> tools/kexec/qemu-webos.sh <rootfs.sqfs, lzo>
set -euo pipefail
IMG=$(readlink -f "$1"); W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; R=$W/tv; mkdir -p "$R"/{bin,sbin,proc,sys,dev,tmp,w}; cp "$BUSYBOX" "$R/bin/busybox"; ln -s busybox "$R/bin/sh"
cat > "$R/t.py" <<'P'
import os,time,threading,select,signal,socket,tempfile,ctypes
def t(name,f):
    try: r=f(); print('ok  ' if r is not False else 'BAD ',name,'' if r in(True,None) else r,flush=True)
    except BaseException as e: print('BAD ',name,repr(e),flush=True)
def near(f,want):
    a=time.monotonic(); f(); d=time.monotonic()-a; return want-0.02<=d<want+0.6
f=tempfile.NamedTemporaryFile(dir='/tmp'); f.write(b'x'*1234); f.flush()
t('statx: size, mode',lambda: (lambda s: s.st_size==1234 and s.st_mode==0o100600 and s.st_nlink==1)(os.stat(f.name)))
t('statx: device numbers',lambda: (lambda s:(os.major(s.st_rdev),os.minor(s.st_rdev))==(1,3))(os.stat('/dev/null')))
t('statx: missing file',lambda: not os.path.exists('/tmp/nope'))
t('statx: symlink itself',lambda: (os.symlink('/dev/null','/tmp/l'),os.lstat('/tmp/l').st_size==9)[1])
def ut(): os.utime(f.name,ns=(1234567890123456789,2000000000123456789)); s=os.stat(f.name); return s.st_mtime_ns==2000000000123456789 and s.st_atime_ns==1234567890123456789
t('utimensat: set and read back',ut)
t('clock_gettime',lambda: time.time()>0 and time.monotonic()>0 and time.clock_getres(time.CLOCK_MONOTONIC)<0.02)
t('clock_nanosleep',lambda: near(lambda: time.sleep(0.3),0.3))
c=ctypes.CDLL(None,use_errno=True)
t('select timeout',lambda: near(lambda: select.select([],[],[],0.3),0.3))
r,w=os.pipe(); os.write(w,b'x'); t('select ready',lambda: select.select([r],[],[],5)[0]==[r])
t('poll timeout',lambda: (lambda p: near(lambda: p.poll(300),0.3))(select.poll()))
class TS(ctypes.Structure): _fields_=[('s',ctypes.c_long),('n',ctypes.c_long)]
t('ppoll',lambda: near(lambda: c.ppoll(None,0,ctypes.byref(TS(0,300000000)),None),0.3))
t('sigtimedwait timeout',lambda: near(lambda: signal.sigtimedwait([signal.SIGUSR1],0.3),0.3))
def sg(): signal.pthread_sigmask(signal.SIG_BLOCK,[signal.SIGUSR1]); os.kill(os.getpid(),signal.SIGUSR1); return signal.sigtimedwait([signal.SIGUSR1],5).si_signo==signal.SIGUSR1
t('sigtimedwait signal',sg)
t('futex: lock timeout',lambda: (lambda l:(l.acquire(),near(lambda: l.acquire(timeout=0.3),0.3))[1])(threading.Lock()))
t('futex: condition',lambda: (lambda c: c.__enter__() and near(lambda: c.wait(0.3),0.3))(threading.Condition()))
def th():
    n=[0]; l=threading.Lock()
    def g():
        for _ in range(2000):
            with l: n[0]+=1
    a=[threading.Thread(target=g) for _ in range(8)]; [x.start() for x in a]; [x.join() for x in a]; return n[0]==16000
t('8 threads',th)
def al():
    hit=[]; signal.signal(signal.SIGALRM,lambda *a: hit.append(1)); signal.setitimer(signal.ITIMER_REAL,0.2); time.sleep(0.5); return hit==[1]
t('timer during sleep (restart)',al)
class IT(ctypes.Structure): _fields_=[('i',TS),('v',TS)]
def tf():
    fd=c.timerfd_create(1,0); assert c.timerfd_settime(fd,0,ctypes.byref(IT(TS(0,0),TS(0,300000000))),None)==0; g=IT(); assert c.timerfd_gettime(fd,ctypes.byref(g))==0 and 0<g.v.n<=300000000; return near(lambda: os.read(fd,8),0.3)
t('timerfd',tf)
def sem():
    i=c.semget(0,1,0o1600); op=(ctypes.c_short*3)(0,-1,0); ok=near(lambda: c.semtimedop(i,op,1,ctypes.byref(TS(0,300000000))),0.3); return ok and ctypes.get_errno()==11
t('semtimedop',sem)
def mm():
    a,b=socket.socketpair(socket.AF_UNIX,socket.SOCK_DGRAM); a.send(b'hey'); buf=ctypes.create_string_buffer(8); iov=(ctypes.c_uint32*2)(ctypes.addressof(buf),8); m=(ctypes.c_uint32*8)(0,0,ctypes.addressof(iov),1,0,0,0,0); return c.recvmmsg(b.fileno(),m,1,0,ctypes.byref(TS(1,0)))==1 and buf.raw[:3]==b'hey' and m[7]==3
t('recvmmsg',mm)
t('sched_rr_get_interval',lambda: os.sched_rr_get_interval(0)>=0)
import subprocess; t('start a program',lambda: subprocess.run(['/bin/echo','hi'],capture_output=True,timeout=20).stdout==b'hi\n')
P
cat > "$R/sbin/init" <<'I'
#!/bin/sh
export PATH=/bin; for a in mount uname mkdir chroot cp cat reboot echo timeout env; do busybox ln -s busybox /bin/$a; done
mount -t proc proc /proc; mount -t devtmpfs dev /dev
mount -t squashfs -o ro /dev/vda /w || echo "cannot mount webOS 26"
mount -t tmpfs t /w/tmp; mount -t proc p /w/proc; mount -t devtmpfs d /w/dev; cp /t.py /w/tmp/
r() { n=$1; shift; echo "== $n"; env -i PATH=/usr/bin:/bin:/usr/sbin:/sbin HOME=/tmp TMPDIR=/tmp timeout -t 100 chroot /w "$@" </dev/null 2>&1; echo "-- exit $?"; }
echo "######## kernel $(uname -r), LG's own C library"
r "list a folder" /bin/ls -ld /usr/bin
r "sleep" /bin/sleep 1
r "python" /usr/bin/python3 -B /tmp/t.py
r "node" /usr/bin/node -e 'const t=Date.now();setTimeout(()=>{require("fs").stat("/usr/bin/node",(e,s)=>console.log("node",process.version,e?e.message:"stat ok "+s.size,"timer",Date.now()-t>=290))},300)'
r "systemd" /usr/bin/systemctl --version
echo "######## end"; reboot -f
I
chmod +x "$R/sbin/init"; mkfs.ext4 -q -O ^orphan_file,^metadata_csum_seed,^metadata_csum -d "$R" "$W/tv.img" 32M
timeout "${LIMIT:-400}" qemu-system-aarch64 -M virt,gic-version=2 -cpu cortex-a53 -smp 4 -m 1536 -nographic -no-reboot -kernel "$KERNEL" -append "root=/dev/vdb rootfstype=ext4 rw console=ttyAMA0 loglevel=3 panic=2" \
  -drive file="$W/tv.img",format=raw,if=none,id=a -device virtio-blk-device,drive=a \
  -drive file="$IMG",format=raw,if=none,id=b,readonly=on -device virtio-blk-device,drive=b </dev/null 2>&1 | tr -d '\r'
