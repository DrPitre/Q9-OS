#!/usr/bin/env python3
"""Boot Q9 with xHCI keyboard input through the existing IOMan/SCF path."""
from pathlib import Path
import json,os,selectors,shutil,socket,subprocess,tempfile,time
root=Path(__file__).resolve().parents[1];out=root/'build/usb-console'
subprocess.run(['sh',str(root/'build.sh'),str(out)],check=True,env={**os.environ,'Q9A_USB_HOST':'1','Q9A_RESIDENT_COMMANDS':'all'})
for hub in [False,True]:
 with tempfile.TemporaryDirectory(prefix='q9kbd-') as tmp:
  monitor=Path(tmp)/'qmp';log=bytearray();qmp=None;selector=selectors.DefaultSelector()
  cmd=[shutil.which('qemu-system-aarch64') or 'qemu-system-aarch64','-machine','virt,gic-version=2','-cpu','cortex-a72','-m','128M',
   '-kernel',str(out/'q9boot.elf'),'-display','none','-monitor','none','-serial','stdio','-qmp',f'unix:{monitor},server=on,wait=off','-device','qemu-xhci,id=xhci']
  if hub:cmd+=['-device','usb-hub,id=hub,bus=xhci.0,port=1']
  cmd+=['-device',f'usb-kbd,id=keyboard,bus=xhci.0,port={"1.1" if hub else "1"}']
  p=subprocess.Popen(cmd,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
  selector.register(p.stdout,selectors.EVENT_READ)
  try:
   end=time.monotonic()+5
   while not monitor.exists():assert p.poll() is None and time.monotonic()<end;time.sleep(.01)
   qmp=socket.socket(socket.AF_UNIX,socket.SOCK_STREAM);qmp.settimeout(5);qmp.connect(str(monitor));stream=qmp.makefile('rwb',buffering=0)
   assert 'QMP' in json.loads(stream.readline())
   def command(name,arguments=None):
    request={'execute':name}
    if arguments is not None:request['arguments']=arguments
    stream.write(json.dumps(request).encode()+b'\n')
    while True:
     response=json.loads(stream.readline());assert 'error' not in response,response
     if 'return' in response:return response['return']
   command('qmp_capabilities')
   def expect(marker,start=0,seconds=8):
    end=time.monotonic()+seconds
    while marker not in log[start:]:
     assert time.monotonic()<end,(marker,bytes(log[-3000:]))
     for key,_ in selector.select(.05):
      data=os.read(key.fd,4096);assert data,bytes(log);log.extend(data)
   def key(code):
    command('send-key',{'keys':[{'type':'qcode','data':code}],'hold-time':15});time.sleep(.025)
   def typed(text,marker):
    start=len(log)
    for c in text:key('spc' if c==' ' else 'minus' if c=='-' else c)
    key('ret');expect(marker,start);expect(b'q9> ',start+len(text)+2)
    return bytes(log[start:])
   expect(b'q9> ')
   assert b'usb keyboard works\r\n' in typed('echo usb keyboard works',b'usb keyboard works\r\n')
   assert b'procs' in typed('procs',b'Module & I/O')
   # Backspace editing and Ctrl-C must go through SCF, not a second line editor.
   start=len(log)
   for c in 'echo baad':key('spc' if c==' ' else c)
   key('backspace');key('backspace');key('d');key('ret');expect(b'bad\r\n',start)
   start=len(log)
   for c in 'echo canceled':key('spc' if c==' ' else c)
   command('send-key',{'keys':[{'type':'qcode','data':'ctrl'},{'type':'qcode','data':'c'}],'hold-time':15})
   time.sleep(.05);expect(b'q9> ',start)
   typed('echo after cancel',b'after cancel\r\n')
   command('device_del',{'id':'keyboard'});time.sleep(.3)
   command('device_add',{'driver':'usb-kbd','id':'keyboard2','bus':'xhci.0','port':'1.1' if hub else '1'})
   time.sleep(.5);typed('echo reconnected',b'reconnected\r\n')
   start=len(log)
   for c in 'halt':key(c)
   key('ret');expect(b'Shutting down.',start);p.wait(timeout=5)
   print('PASS Q9 USB console '+('hub' if hub else 'direct')+': IOMan/SCF shell, commands, editing, unplug/replug and halt',flush=True)
  finally:
   if p.poll() is None:p.terminate();p.wait(timeout=5)
   selector.close()
   if qmp:qmp.close()
   (out/('hub-console.log' if hub else 'direct-console.log')).write_bytes(log)
