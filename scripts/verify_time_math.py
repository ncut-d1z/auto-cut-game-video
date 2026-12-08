"""Optional developer validation; Python is not a product/build/CTest dependency.

Usage: python scripts/verify_time_math.py path/to/time_oracle_driver
Prints a deterministic independent reference result as JSON.
"""
import random, subprocess, json, hashlib, sys
from fractions import Fraction
from pathlib import Path
if len(sys.argv) != 2:
    raise SystemExit('Usage: python scripts/verify_time_math.py path/to/time_oracle_driver')
driver = str(Path(sys.argv[1]).resolve())
seed=44135
r=random.Random(seed)
lo=-(1<<63); hi=(1<<63)-1; im=(1<<31)-1
special_ticks=[lo,lo+1,-90000,-1,0,1,48000,90000,hi-1,hi]
special_bases=[1,2,3,1000,1001,30000,48000,90000,im-1,im]
def ticks(): return r.choice(special_ticks) if r.randrange(3)==0 else r.randint(lo,hi)
def factor(): return r.choice(special_bases) if r.randrange(3)==0 else r.randint(1,im)
commands=[]; expected=[]
for _ in range(12000):
 a,b=ticks(),ticks(); an,ad,bn,bd=[factor() for _ in range(4)]
 v=Fraction(a*an,ad)-Fraction(b*bn,bd)
 commands.append(f'C {a} {an} {ad} {b} {bn} {bd}')
 expected.append(str((v>0)-(v<0)))
for _ in range(12000):
 a=ticks(); an,ad,bn,bd=[factor() for _ in range(4)]
 v=Fraction(a*an*bd,ad*bn); sign=-1 if v<0 else 1
 q,rem=divmod(abs(v.numerator),v.denominator)
 result=[sign*q, v.numerator//v.denominator, -((-v.numerator)//v.denominator),sign*(q+(2*rem>=v.denominator)),sign*q if rem==0 else None]
 for mode,value in enumerate(result):
  commands.append(f'R {a} {an} {ad} {bn} {bd} {mode}')
  expected.append(str(value) if value is not None and lo<=value<=hi else 'E')
input_text='\n'.join(commands)+'\n'
out=subprocess.run([driver],input=input_text,text=True,capture_output=True,check=True)
actual=out.stdout.splitlines()
if len(actual) != len(expected):
    raise AssertionError(('Wrong output count', len(actual), len(expected)))
for i,(a,e) in enumerate(zip(actual,expected)):
 if a!=e: raise AssertionError((i,commands[i],a,e))
summary={'seed':seed,'comparisons':12000,'rescale_inputs':12000,'rounding_modes_per_input':5,'total_cases':len(commands),'mismatches':0,'oracle':'Python fractions.Fraction with arbitrary-precision integers','input_sha256':hashlib.sha256(input_text.encode()).hexdigest(),'result_sha256':hashlib.sha256(out.stdout.encode()).hexdigest()}
print(json.dumps(summary,indent=2))
