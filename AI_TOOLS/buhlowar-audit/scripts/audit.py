"""Read compact audit context or validate a pending docs-only step. Run at project root."""
import argparse, re, subprocess as sp
from pathlib import Path
from sys import exit

def git(*a):
    return sp.check_output(['git', *a]).decode().strip()

def require(ok, msg):
    if not ok:
        exit(msg)

ap=argparse.ArgumentParser()
ap.add_argument('action',choices=['context','check'])
ap.add_argument('item',help='A01..A35')
ap.add_argument('--base',required=True,help='full main commit SHA obtained from GitHub')
ap.add_argument('--decision',action='store_true',help='verify a final choice')
args=ap.parse_args()
item=args.item.upper().replace('А','A')
require(re.fullmatch(r'A(0[1-9]|[12][0-9]|3[0-5])',item),'Expected A01..A35')
require(git('rev-parse','--show-toplevel')==str(Path.cwd()),'Run at project root')
require(git('rev-parse','HEAD')==args.base,'HEAD differs from main. Compare changes first.')
docs=['docs/AUDIT_DISCUSSIONS.md','docs/WORK_PLAN.md','CHANGELOG.md']
require(Path('AI_RULES.md').exists(),'Missing project rules')
d,p,c=[Path(f).read_text(encoding='utf-8') for f in docs]
a=item.lower()
anchor=f'<a id="{a}"></a>'
def section(s):
    if anchor not in s:
        return ''
    tail=s.split(anchor,1)[1]
    return re.split(r'(?m)^<a id="a\d\d">|^## [1-9]\. |^### 4\.\d',tail,1)[0].strip()
status=git('status','--porcelain')
print(item,args.base[:10],c.splitlines()[0],status[:700] or 'clean')
if args.action=='context':
    audit=Path('docs/BuhloWar_independent_audit_2026-12-22.md').read_text(encoding='utf-8')
    match=re.search(r'^### '+item+r'\b.*?(?=^### A\d\d\b|^## |\Z)',audit,re.S|re.M)
    if match:
        print(re.sub(r'\[([^\]]+)\]\(https://github.com/[^)]+\)',r'\1',match.group())[:2200])
    print('План:',section(p)[:1150] or 'нет записи')
    print('Диалог:',section(d)[-750:] or 'нет записи')
    exit()
require(set(git('diff','--name-only','HEAD').splitlines())==set(docs),'Expected only the three audit documents in diff')
require(not git('ls-files','--others','--exclude-standard'),'Check untracked files before publishing')
require(not git('diff','--diff-filter=ADRTUXB','--name-only','HEAD'),'Unexpected file operation')
sp.run(['git','diff','--check','HEAD'],check=True)
old=[sp.check_output(['git','show','HEAD:'+f]).decode() for f in docs]
require(c.endswith(old[2]) and len(c)>len(old[2]),'Changelog must be prepended')
require(item in c[:-len(old[2])].replace('А','A'),'Missing item in changelog')
first='<a id="a01"></a>'
require(first in old[0] and first in d and d[d.index(first):].startswith(old[0][old[0].index(first):].rstrip()),'Previous discussion modified')
require(len(d)>len(old[0]),'Missing new discussion')
for s in (d,p):
    require(s.count(anchor)==1,'Expected one item anchor per document')
require('](#'+a+')' in d.split(first,1)[0],'Missing contents link')
require('AUDIT_DISCUSSIONS.md#'+a in section(p),'Missing discussion link')
if args.decision:
    require(p.index(anchor)<p.index('## 4. Ждут решения автора'),'Decision still in pending section')
    for target in re.findall(r'AUDIT_DISCUSSIONS.md#([a-z0-9-]+)',section(p)):
        require(f'id="{target}"' in d,'Missing discussion anchor '+target)
print(git('diff','--stat','HEAD'))
print('Documentation checks passed. Review the diff before publishing.')
