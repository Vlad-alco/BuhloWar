"""Import one exact GitHub commit object from git/commits/<sha> JSON on stdin.
Run after verifying the index tree. Does not stage files or move any branch."""
import datetime as dt
import json
import re
import subprocess as sp
import sys

def git(*args, data=None):
    return sp.check_output(['git', *args],input=data).decode().strip()

item=json.load(sys.stdin)
oid=item['sha']
tree=git('write-tree')
if not re.fullmatch('[a-f0-9]{40}',oid) or tree!=item['tree']['sha']:
    sys.exit('Stop: index and GitHub tree differ.')
def identity(key):
    x=item[key]
    stamp=int(dt.datetime.fromisoformat(x['date'].replace('Z','+00:00')).timestamp())
    return f"{key} {x['name']} <{x['email']}> {stamp} +0000\n"
parents=''.join('parent '+x['sha']+'\n' for x in item['parents'])
header='tree '+tree+'\n'+parents+identity('author')+identity('committer')+'\n'
# GitHub converts times to UTC. Restore the original common timezone if known by the object ID.
from itertools import product
zones=['+0000']+[f'{sign}{m//60:02}{m%60:02}' for sign in ['+','-'] for m in range(15,841,15)]
for zone,ending in product(zones,['','\n']):
    data=(header.replace(' +0000\n',' '+zone+'\n')+item['message']+ending).encode()
    if git('hash-object','-t','commit','--stdin',data=data)==oid:
        print(git('hash-object','-w','-t','commit','--stdin',data=data))
        break
else:
    sys.exit('Commit metadata differs (e.g. signed or different timezones). Keep verified snapshot, do not move refs.')
