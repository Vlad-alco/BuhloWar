"""Read compact audit context or validate a pending docs-only step. Run at project root."""
import argparse, re, subprocess as sp
from pathlib import Path
from sys import exit

def git(*a):
    return sp.check_output(['git', *a]).decode().strip()

def require(ok, msg):
    if not ok:
        exit(msg)

ANCHOR = re.compile(r'^<a id="([a-z0-9-]+)"></a>\s*$', re.M)

def records(doc):
    """Return exact anchored ranges without cutting individual passages."""
    matches = list(ANCHOR.finditer(doc))
    result = []
    for i, match in enumerate(matches):
        end = matches[i+1].start() if i+1 < len(matches) else len(doc)
        result.append((match.group(1), match.start(), doc[match.end():end].strip()))
    return result

def current_handoff(plan):
    """Newest explicitly marked handoff; stop before earlier history."""
    match = re.search(r'^<a id="new-chat"></a>\s*\n(## Переход в новый чат[^\n]*\n)', plan, re.M)
    require(match is not None, 'Не найдена актуальная точка перехода; проверь начало WORK_PLAN.md вручную.')
    rest = plan[match.end():]
    boundary = re.search(r'(?m)^\*\*Предыдущая точка перехода\b|^## |^<a id=', rest)
    body = rest[:boundary.start()] if boundary else rest
    result = match.group(1) + body
    require(len(result) <= 12000, 'Граница актуальной точки неясна; найди её вручную. Не загружай всю историю.')
    return result.strip()

def source_section(doc, anchor):
    matches = [(pos, body) for name, pos, body in records(doc) if name == anchor]
    require(len(matches) == 1, f'Якорь {anchor}: найдено {len(matches)}; уточни адрес.')
    pos, body = matches[0]
    return doc.count('\n',0,pos)+1, body

def index_item(doc, item):
    a = item.lower()
    pattern = re.compile(r'(?<![А-Яа-яA-Za-z0-9])[AА]'+item[1:]+r'(?![0-9])', re.I)
    for name, pos, body in records(doc):
        heading = next((line for line in body.splitlines() if line.startswith('#')), '')
        if name == a or name.startswith(a+'-') or pattern.search(heading):
            yield name, doc.count('\n',0,pos)+1, heading

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('action',choices=['handoff','context','check'])
    ap.add_argument('item',nargs='?',help='A01..A35 (для context/check)')
    ap.add_argument('--base',required=True,help='full main commit SHA obtained from GitHub')
    ap.add_argument('--decision',action='store_true',help='verify a final choice')
    ap.add_argument('--audit',action='store_true',help='полный исходный пункт аудита')
    ap.add_argument('--anchor',action='append',default=[],help='точный якорь обсуждения; можно повторять')
    ap.add_argument('--plan-anchor',action='append',default=[],help='точный якорь плана; можно повторять')
    args=ap.parse_args()
    require(Path(git('rev-parse','--show-toplevel')).resolve()==Path.cwd().resolve(),'Run at project root')
    require(git('rev-parse','HEAD')==args.base,'HEAD differs from main. Compare changes first.')
    require(Path('AI_RULES.md').exists(),'Missing project rules')
    if args.action=='handoff':
        require(not args.item and not args.anchor and not args.plan_anchor and not args.decision and not args.audit,
                'handoff uses only --base')
        print('HEAD:',args.base)
        print(current_handoff(Path('docs/WORK_PLAN.md').read_text(encoding='utf-8')))
        print('Сверь указанный следующий шаг, полное решение по ссылке и состояние рабочей копии. Это не новое разрешение.')
        return
    require(args.item is not None,'Specify A01..A35')
    item=args.item.upper().replace('А','A')
    require(re.fullmatch(r'A(0[1-9]|[12][0-9]|3[0-5])',item),'Expected A01..A35')
    docs=['docs/AUDIT_DISCUSSIONS.md','docs/WORK_PLAN.md','CHANGELOG.md']
    d,p=[Path(f).read_text(encoding='utf-8') for f in docs[:2]]
    a=item.lower()
    anchor=f'<a id="{a}"></a>'
    def section(s):
        if anchor not in s:
            return ''
        tail=s.split(anchor,1)[1]
        return re.split(r'(?m)^<a id="a\d\d">|^## [1-9]\. |^### 4\.\d',tail,1)[0].strip()
    if args.action=='context':
        require(not args.decision,'--decision is for check')
        print(item,'HEAD:',args.base)
        if args.audit:
            path='docs/BuhloWar_independent_audit_2026-12-22.md'
            audit=Path(path).read_text(encoding='utf-8')
            match=re.search(r'^### '+item+r'\b.*?(?=^### A\d\d\b|^## |\Z)',audit,re.S|re.M)
            require(match is not None, f'Пункт {item} не найден в {path}; проверь файл вручную.')
            require(len(match.group())<=20000, f'{path}:{audit.count(chr(10),0,match.start())+1}: большой пункт, прочитай нужные диапазоны локально.')
            print(f'\n{path}:{audit.count(chr(10),0,match.start())+1}\n{match.group().rstrip()}')
        if args.anchor or args.plan_anchor:
            for path, data, anchors in ((docs[0],d,args.anchor),(docs[1],p,args.plan_anchor)):
                for name in dict.fromkeys(anchors):
                    line, body = source_section(data,name)
                    require(len(body)<=20000, f'{path}:{line} #{name}: большой раздел ({len(body)} символов). Прочитай нужные диапазоны строк локально до следующего якоря, без потери значимых аргументов.')
                    print(f'\n{path}:{line} #{name} (до следующего якоря)\n{body}')
            print('\nПроверь ссылки на связанные решения и новые уточнения в оглавлении/поиском. Якорь сам по себе не подтверждает актуальность или разрешение.')
        elif not args.audit:
            for path,data in ((docs[0],d),(docs[1],p)):
                print(f'\n{path}: выборка заголовков, не полный диалог')
                for name,line,heading in index_item(data,item):
                    print(f'{line}: #{name} {heading}')
            print('Исходный пункт: добавь --audit при необходимости. Дочитай точные якоря параметрами --anchor/--plan-anchor, включая связанные решения и уточнения. Не считай этот список решением.')
        return
    require(not args.anchor and not args.plan_anchor and not args.audit,'Anchor and --audit options are for context')
    c=Path(docs[2]).read_text(encoding='utf-8')
    status=git('status','--porcelain')
    print(item,args.base[:10],c.splitlines()[0],status[:700] or 'clean')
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

if __name__ == "__main__":
    main()
