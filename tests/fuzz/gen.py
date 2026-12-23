import random, sys
# Generates a random, terminating Caelix program that stresses scoping: assignments to a small pool of names in
# nested blocks / functions / closures / loops / try-catch, with every read wrapped so errors are printed, not fatal.
NAMES = ["a", "b", "c", "d"]
class G:
    def __init__(self, seed):
        self.r = random.Random(seed); self.out = []; self.fn_id = 0; self.funcs = []   # callable zero-arg functions defined so far
        self.depth = 0; self.lets = 0
    def w(self, ind, s): self.out.append("  " * ind + s)
    def name(self): return self.r.choice(NAMES)
    def expr(self):
        k = self.r.random()
        if k < 0.35: return str(self.r.randint(0, 9))
        if k < 0.65: return self.r.choice(["a", "b"])
        if k < 0.8: return "%s + %d" % (self.r.choice(["a", "b"]), self.r.randint(1, 5))
        return '"s%d"' % self.r.randint(0, 9)
    def show(self, ind, n=None):
        n = n or self.name()
        kw = self.r.choice(["display", "say"])
        self.w(ind, "try"); self.w(ind + 1, "%s \"%s\", %s" % (kw, n, n)); self.w(ind, "catch err"); self.w(ind + 1, "%s \"%s:\", err" % (kw, n))
    def block(self, ind, budget, in_func, in_loop):
        for _ in range(self.r.randint(1, 4)):
            self.stmt(ind, budget - 1, in_func, in_loop)
    def stmt(self, ind, budget, in_func, in_loop):
        r = self.r.random()
        if budget <= 0: r = self.r.random() * 0.5
        elif self.r.random() < 0.30: r = 0.93 + self.r.random() * 0.07      # extra calls
        elif self.r.random() < 0.18: r = 0.84 + self.r.random() * 0.07      # extra function definitions
        if r < 0.04:                                    # let: a read-only variable, then an attempt to change it
            self.lets += 1; v = "l%d" % self.lets
            self.w(ind, "let %s = %s" % (v, self.expr()))
            self.show(ind, v)
            if self.r.random() < 0.7:
                self.w(ind, "try"); self.w(ind + 1, self.r.choice(["%s = 1", "%s += 1", "%s++"]) % v); self.w(ind, "catch err"); self.w(ind + 1, "display \"ro:\", err")
        elif r < 0.08:                                  # x++ / x-- inside an expression
            self.w(ind, "try"); self.w(ind + 1, "%s = %s%s + %d" % (self.name(), self.r.choice(["a", "b"]), self.r.choice(["++", "--"]), self.r.randint(0, 3)))
            self.w(ind, "catch err"); self.w(ind + 1, "display \"pf:\", err")
        elif r < 0.28:
            self.w(ind, "%s = %s" % (self.name(), self.expr()))
        elif r < 0.36:
            n = self.name(); self.w(ind, "try"); self.w(ind + 1, "%s += %d" % (n, self.r.randint(1, 3))); self.w(ind, "catch err"); self.w(ind + 1, "display \"cmp:\", err")
        elif r < 0.52:
            self.show(ind)
        elif r < 0.60:
            self.w(ind, "if %s %s %d" % (self.r.choice(["a", "b"]), self.r.choice(["==", "!="]), self.r.randint(0, 6)))
            self.w(ind + 1, "pass")
            self.block(ind + 1, budget, in_func, in_loop)
            if self.r.random() < 0.5:
                self.w(ind, "else"); self.block(ind + 1, budget, in_func, in_loop)
        elif r < 0.66:
            v = self.name(); self.w(ind, "for %s in 1, %d" % (v, self.r.randint(1, 3)))
            self.w(ind + 1, "pass")
            self.block(ind + 1, budget, in_func, True)
        elif r < 0.70:
            self.w(ind, "repeat %d times" % self.r.randint(1, 2)); self.w(ind + 1, "pass"); self.block(ind + 1, budget, in_func, True)
        elif r < 0.74 and in_loop:
            self.w(ind, "if %s == %d" % (self.r.choice(["a", "b"]), self.r.randint(0, 4))); self.w(ind + 1, self.r.choice(["skip", "stop"]))
        elif r < 0.82:
            self.w(ind, "try"); self.w(ind + 1, "pass"); self.block(ind + 1, budget, in_func, in_loop)
            if self.r.random() < 0.6: self.w(ind + 1, 'fail "boom"')
            self.w(ind, "catch err"); self.w(ind + 1, "pass"); self.block(ind + 1, budget, in_func, in_loop)
        elif r < 0.92 and self.depth < 2:
            self.fn_id += 1; fname = "f%d" % self.fn_id
            self.w(ind, "function %s()" % fname); self.depth += 1
            self.w(ind + 1, "pass")
            self.block(ind + 1, budget - 1, True, False)
            if self.r.random() < 0.5: self.w(ind + 1, "give %s" % self.expr())
            self.depth -= 1
            self.funcs.append(fname)
        elif self.funcs:
            f = self.r.choice(self.funcs)
            self.w(ind, "try"); self.w(ind + 1, "display \"%s ->\", %s()" % (f, f)); self.w(ind, "catch err"); self.w(ind + 1, "display \"call:\", err")
        else:
            self.w(ind, "%s = %s" % (self.name(), self.expr()))
    def program(self):
        self.w(0, "a = %d" % self.r.randint(0, 3)); self.w(0, "b = %d" % self.r.randint(0, 3))
        for _ in range(self.r.randint(4, 9)): self.stmt(0, 3, False, False)
        for n in NAMES: self.show(0, n)
        for f in self.funcs[:5]:
            self.w(0, "try"); self.w(1, "display \"end %s\", %s()" % (f, f)); self.w(0, "catch err"); self.w(1, "display \"end call:\", err")
        for n in NAMES: self.show(0, n)
        return "\n".join(self.out) + "\n"
if __name__ == "__main__":
    print(G(int(sys.argv[1])).program(), end="")
