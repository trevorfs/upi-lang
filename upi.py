#!/usr/bin/env python3
import sys, re
class Return(Exception):
    def __init__(self,v): self.v=v
class Upi:
    def __init__(self):
        self.vars={}; self.funcs={}
    def eval_expr(self,expr,env):
        expr=expr.strip()
        # function call: add 2 and 3
        m=re.match(r'^(\w+) (.+) and (.+)$',expr)
        if m and m.group(1) in self.funcs:
            name,a,b=m.groups(); params,body=self.funcs[name]
            local=dict(env); local[params[0]]=self.eval_expr(a,env); local[params[1]]=self.eval_expr(b,env)
            try: self.run(body,local)
            except Return as r: return r.v
            return None
        # binary ops
        for op in ['==','!=','>=','<=','+','-','*','/','>','<']:
            # split on last occurrence outside quotes, simple
            parts=self.split_op(expr,op)
            if parts:
                l,r=parts; lv=self.eval_expr(l,env); rv=self.eval_expr(r,env)
                return {'+':lv+rv,'-':lv-rv,'*':lv*rv,'/':lv/rv,'==':lv==rv,'!=':lv!=rv,'>':lv>rv,'<':lv<rv,'>=':lv>=rv,'<=':lv<=rv}[op]
        if expr.startswith('"') and expr.endswith('"'): return expr[1:-1]
        if re.fullmatch(r'-?\d+',expr): return int(expr)
        if re.fullmatch(r'-?\d+\.\d+',expr): return float(expr)
        if expr in ('true','false'): return expr=='true'
        if expr in env: return env[expr]
        if expr in self.vars: return self.vars[expr]
        raise NameError(f"unknown name: {expr}")
    def split_op(self,expr,op):
        inq=False; i=len(expr)-len(op)
        while i>0:
            # crude quote check
            if expr[:i].count('"')%2==0 and expr[i:i+len(op)]==op:
                # avoid matching unary minus at start handled by i>0
                return expr[:i],expr[i+len(op):]
            i-=1
        return None
    def run(self,lines,env=None):
        if env is None: env=self.vars
        i=0
        while i<len(lines):
            line=lines[i].strip(); i+=1
            if not line or line.startswith('#'): continue
            m=re.match(r'^let (\w+) be (.+)$',line)
            if m: env[m.group(1)]=self.eval_expr(m.group(2),env); continue
            m=re.match(r'^show (.+) then (.+)$',line)
            if m: print(self.eval_expr(m.group(1),env),self.eval_expr(m.group(2),env)); continue
            m=re.match(r'^show (.+)$',line)
            if m: print(self.eval_expr(m.group(1),env)); continue
            m=re.match(r'^give (.+)$',line)
            if m: raise Return(self.eval_expr(m.group(1),env))
            m=re.match(r'^to (\w+) (\w+) and (\w+):$',line)
            if m:
                body=[]
                while i<len(lines) and (lines[i].startswith('    ') or lines[i].startswith('\t')):
                    body.append(lines[i].strip()); i+=1
                self.funcs[m.group(1)]=([m.group(2),m.group(3)],body); continue
            m=re.match(r'^when (.+):$',line)
            if m:
                body=[]
                while i<len(lines) and (lines[i].startswith('    ') or lines[i].startswith('\t')):
                    body.append(lines[i].strip()); i+=1
                if self.eval_expr(m.group(1),env): self.run(body,env)
                continue
            m=re.match(r'^repeat (\d+) times:$',line)
            if m:
                body=[]
                while i<len(lines) and (lines[i].startswith('    ') or lines[i].startswith('\t')):
                    body.append(lines[i].strip()); i+=1
                for _ in range(int(m.group(1))): self.run(body,env)
                continue
            raise SyntaxError(f"cannot understand: {line}")
if __name__=='__main__':
    src=open(sys.argv[1]).read().splitlines() if len(sys.argv)>1 else sys.stdin.read().splitlines()
    Upi().run(src)
