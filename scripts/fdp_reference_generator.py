import struct, pathlib, math, array
# The FMOD Designer XML fragments (sounddef.xml, event.xml, bankheader.xml,
# bankwaveform.xml) the projects are assembled from. They are not in the
# repository: cut them out of a project saved by FMOD Designer 4.x and pass the
# folder. (The path used to be a scratch folder of the session that wrote this.)
import sys
if len(sys.argv) < 2:
    sys.exit('usage: fdp_reference_generator.py <folder with the .xml templates>')
T=pathlib.Path(sys.argv[1])
sounddef=T.joinpath('sounddef.xml').read_text(); event=T.joinpath('event.xml').read_text()
bankhdr=T.joinpath('bankheader.xml').read_text(); bankwave=T.joinpath('bankwaveform.xml').read_text()
def guid(n):
    h=('%032x'%(0x1000000000000000000000000000+n*0x9E3779B97F4A7C15))[-32:]
    return '{%s-%s-%s-%s-%s}'%(h[:8],h[8:12],h[12:16],h[16:20],h[20:32])
def wav(path,secs=0.05,rate=44100,freq=440):
    n=int(secs*rate); a=array.array('h',[int(math.sin(2*math.pi*freq*i/rate)*8000) for i in range(n)]); data=a.tobytes()
    open(path,'wb').write(b'RIFF'+struct.pack('<I',36+len(data))+b'WAVE'+b'fmt '+struct.pack('<IHHIIHH',16,1,1,rate,rate*2,2,16)+b'data'+struct.pack('<I',len(data))+data)
def make(projName, evs, outdir):
    outdir=pathlib.Path(outdir); outdir.mkdir(parents=True,exist_ok=True); N=len(evs)
    for i,(en,sn,wn) in enumerate(evs): wav(outdir/wn, freq=300+50*i)
    def sd(i,en,sn,wn):
        return sounddef.replace('<name>/Sequence/One</name>','<name>%s</name>'%sn).replace('{e5ed2d48-18b0-425e-bd1f-dabfd101ab51}',guid(1000+i)).replace('<filename>media/sequence-one.ogg</filename>','<filename>%s</filename>'%wn).replace('<soundbankname>tutorial_bank</soundbankname>','<soundbankname>bank</soundbankname>')
    def ev(i,en,sn,wn):
        return event.replace('<name>BasicEvent</name>','<name>%s</name>'%en).replace('{29f6f23c-403a-4380-b81a-62d2b30248fc}',guid(2000+i)).replace('<name>/Crickets</name>','<name>%s</name>'%sn)
    def bw(i,wn):
        return bankwave.replace('<filename>media/2011/2011_cycle_off.ogg</filename>','<filename>%s</filename>'%wn).replace('{9a7dd9f5-006d-46bf-88b7-e8f832a6b0c8}',guid(3000+i))
    bh=bankhdr.replace('<name>tutorial_bank</name>','<name>bank</name>').replace('{6e7a5c02-70ca-43b9-a810-f5c20ec4948d}',guid(9000))
    p=['<project>','<name>%s</name>'%projName,'<guid>%s</guid>'%guid(1),'<version>4</version>','<eventgroup_nextid>1</eventgroup_nextid>','<soundbank_nextid>1</soundbank_nextid>','<sounddef_nextid>%d</sounddef_nextid>'%N,'<build_project>1</build_project>','<build_headerfile>0</build_headerfile>','<build_banklists>0</build_banklists>','<build_programmerreport>0</build_programmerreport>','<build_applytemplate>0</build_applytemplate>','<build_continue_on_error>0</build_continue_on_error>','<currentbank>bank</currentbank>','<currentlanguage>default</currentlanguage>','<primarylanguage>default</primarylanguage>','<language>default</language>','<templatefilename></templatefilename>','<templatefileopen>1</templatefileopen>','<sounddeffolder>','<name>master</name>','<guid>%s</guid>'%guid(500),'<open>0</open>']
    for i,(en,sn,wn) in enumerate(evs): p.append(sd(i,en,sn,wn).rstrip())
    p+=['</sounddeffolder>','<eventgroup>','<name>grp</name>','<guid>%s</guid>'%guid(600),'<eventgroup_nextid>0</eventgroup_nextid>','<event_nextid>%d</event_nextid>'%N,'<open>1</open>','<notes></notes>']
    for i,(en,sn,wn) in enumerate(evs): p.append(ev(i,en,sn,wn).rstrip())
    p.append('</eventgroup>'); p.append(bh.rstrip())
    for i,(en,sn,wn) in enumerate(evs): p.append(bw(i,wn).rstrip())
    p+=['</soundbank>','</project>']
    fp=outdir/('%s.fdp'%projName); fp.write_text('\n'.join(p)); return fp
if __name__=='__main__':
    # diverse configs to fit OBCT formulas
    make('px',[('a','/bbbbbbbbb','w0.wav')],'samples/px')       # evt1,snd10
    make('py',[('abcde','/b','w0.wav'),('fg','/hij','w1.wav')],'samples/py')  # evt5,evt2 snd2,snd4
    make('pz',[('Q','/R','q.wav'),('SS','/TT','r.wav'),('UUU','/VVV','s.wav'),('WWWW','/XXXX','t.wav')],'samples/pz') # N=4 varied
    print("generated px,py,pz")
