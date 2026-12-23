# Embeds the root certificates GitHub's hosts chain to (the console's own store is old).
import glob
files = sorted({f for n in ('USERTrust', 'ISRG_Root', 'DigiCert_Global', 'Sectigo') for f in glob.glob(f'/usr/share/ca-certificates/mozilla/*{n}*.crt')})
assert files, 'ca-certificates not installed'
out = ['#pragma once', '#include <stddef.h>', 'typedef struct { const char *ptr; size_t size; } Cert;']
for i, f in enumerate(files):
    pem = open(f).read()
    out.append(f'static const char pem{i}[] = ' + ' '.join('"%s\\n"' % l for l in pem.splitlines()) + ';')
    out.append(f'static const Cert cert{i} = {{ pem{i}, sizeof pem{i} - 1 }};')
out.append('static const Cert *const cert_list[] = { %s };' % ', '.join(f'&cert{i}' for i in range(len(files))))
out.append(f'#define NCERTS {len(files)}')
open('app/certs.h', 'w').write('\n'.join(out) + '\n')
print(len(files), 'certificates')
