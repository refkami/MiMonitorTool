"""Transform a clean, pinned MIT-licensed Microsoft SimpleAudioSample checkout."""
import re, shutil, sys
from pathlib import Path

root = Path(sys.argv[1])
for h in ('Format.h','Queue.h','Bridge.h'):
    shutil.copyfile(Path(__file__).with_name(h),root/'Inc'/h)

def change(name, *pairs):
    p = root/name
    s = p.read_text(encoding='utf-8-sig')
    for before,after in pairs:
        if s.count(before)!=1:
            raise ValueError(f'Unexpected {name} revision near {before[:70]}')
        s = s.replace(before,after)
    p.write_text(s,encoding='utf-8')

change('Main/adapter.cpp',('ntStatus = InstallAllRenderFilters(DeviceObject, Irp, pAdapterCommon);','ntStatus = STATUS_SUCCESS; // Capture only.'))
change('Main/minwavert.h',('class CMiniportWaveRTStream;', '#include "Bridge.h"\nclass CMiniportWaveRTStream;'),
       ('public CUnknown\n{','public CUnknown\n{\npublic:\n    GProBridge bridge;'))
change('Main/minwavert.cpp',('new (PoolFlags, MINWAVERT_POOLTAG)', 'new (POOL_FLAG_NON_PAGED, MINWAVERT_POOLTAG)'),
       ('pWaveHelper->AddRef();','''if (IsEqualGUIDAligned(*PropertyRequest->PropertyItem->Set, GProMicSet))
        return pWaveHelper->bridge.property(PropertyRequest);
    pWaveHelper->AddRef();'''))
table='SIMPLEAUDIOSAMPLE_PROPERTY_ITEM PropertiesMicArrayWaveFilter[] =\n{'
items = ''.join('    {{&GProMicSet, GPro%s, KSPROPERTY_TYPE_%s, PropertyHandler_WaveFilter},0,0,NULL,NULL,NULL,NULL,0},\n' % x
                for x in [('Demand','GET'),('Pcm','SET'),('Flush','SET')])
change('Filters/micarraywavtable.h',(table,'#include "Format.h"\n'+table+'\n'+items))
change('Main/minwavertstream.cpp',
       ('m_pMiniport->StreamClosed(m_ulPin, this);','''if (m_bCapture && m_KsState==KSSTATE_RUN) m_pMiniport->bridge.run(false);
            m_pMiniport->StreamClosed(m_ulPin, this);'''),
       ('m_KsState = State_;','''if (m_bCapture && NT_SUCCESS(ntStatus))
        m_pMiniport->bridge.run(State_ == KSSTATE_RUN);
    m_KsState = State_;'''),
       ('m_ToneGenerator.GenerateSine(m_pDmaBuffer + bufferOffset, runWrite);','m_pMiniport->bridge.read(m_pDmaBuffer + bufferOffset, runWrite);'),
       ('VOID CMiniportWaveRTStream::WriteBytes\n(\n    _In_ ULONG ByteDisplacement\n)', 'VOID CMiniportWaveRTStream::WriteBytes(ULONG ByteDisplacement)'))
p = root/'Main/minwavertstream.cpp'
s = p.read_text()
i = s.index('ULONG bufferOffset',s.index('VOID CMiniportWaveRTStream::WriteBytes'))
s=s[:i]+'''if (!m_pDmaBuffer || !m_ulDmaBufferSize) return;
    if (ByteDisplacement > m_ulDmaBufferSize) {
        RtlZeroMemory(m_pDmaBuffer,m_ulDmaBufferSize);
        return;
    }
    '''+s[i:]
a = s.index('        ReadRegistrySettings();\n        DWORD toneFrequency')
b = s.index('    else if (!g_DoNotCreateDataFiles)',a)
s=s[:a]+'''        if (pWfEx->nSamplesPerSec!=48000 || pWfEx->nChannels!=2 ||
            pWfEx->nBlockAlign!=8 || pWfEx->wBitsPerSample!=32 ||
            pWfEx->nAvgBytesPerSec!=384000) return STATUS_INVALID_PARAMETER;
    }
'''+s[b:]
p.write_text(s)

raw=(root/'Main/SimpleAudioSample.inx').read_bytes()
s=raw.decode('utf-16' if raw.startswith((b'\xff\xfe',b'\xfe\xff')) else 'utf-8-sig').replace('\r\n','\n')
s=re.sub(r'(?ms)^\[SignatureAttributes\].*?(?=^\[Manufacturer\])','',s)
s=re.sub(r'(?ms)^\[SIMPLEAUDIOSAMPLE.I.WaveSpeaker\].*?(?=^\[SIMPLEAUDIOSAMPLE_SA.NT\])','',s)
s='\n'.join(line for line in s.splitlines() if 'Speaker' not in line and 'KSCATEGORY_RENDER' not in line)
s=s.replace('$ARCH$','amd64').replace('$KMDFVERSION$','1.31')
s=re.sub('(?i)simpleaudiosample','GProMic',s)
s=re.sub('(?m)^DriverVer.*','DriverVer=06/01/2026,1.0.0.1',s)
s=re.sub('(?m)^([^=\n]*(?:DeviceDesc|SvcDesc|szPname|CustomName))=("[^"]*"| "[^"]*")$',r'\1="Redmi G Pro 27U Microphone"',s)
s=re.sub('TODO-Set-[A-Za-z]+','GProControl contributors',s)
print('INF', repr(s[:260]))
assert 'ROOT\\GProMic' in s and 'Speaker' not in s and 'GProMic.sys' in s
(root/'GProMic.inf').write_text(s+'\n',encoding='utf-16')
