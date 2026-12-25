"""Caelix IDLE: an editor and a shell for Caelix, in the style of Python's IDLE.

Built into one file with PyInstaller (see .github/workflows/idle.yml), with the caelix program inside.
From a source folder:  make && python3 idle/caelix_idle.py
"""
import codecs
import os
import queue
import re
import subprocess
import sys
import tempfile
import threading
import time
import tkinter as tk
from tkinter import filedialog, messagebox
from tkinter import font as tkfont

BUNDLE = getattr(sys, "_MEIPASS", None)
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOME = os.path.join(BUNDLE, "caelix") if BUNDLE else ROOT
CAELIX = os.path.join(HOME, "caelix.exe" if os.name == "nt" else "caelix")

KEYWORDS = ("if elif else while for in repeat times forever stop skip pass function give class extends try catch "
            "finally use and or not say display ask add remove fail read let mut").split()
BLOCKS = ("if", "elif", "else", "while", "for", "repeat", "forever", "function", "class", "try", "catch", "finally")
TOKEN = re.compile(
    r"(?P<comment>//[^\n]*|/\*.*?\*/)"
    r"|(?P<string>\"(?:\\.|[^\"\\\n])*\"?|'(?:\\.|[^'\\\n])*'?)"
    r"|(?P<number>\b\d+(?:\.\d+)?\b)"
    r"|(?P<keyword>\b(?:%s)\b)"
    r"|(?P<value>\b(?:true|false|null|self|super)\b)"
    r"|(?P<call>\b[A-Za-z_]\w*(?=\())" % "|".join(KEYWORDS), re.S)
COLOURS = {"comment": "#b00020", "string": "#0a7d28", "number": "#7a3e9d", "keyword": "#d36b00",
           "value": "#7a3e9d", "call": "#1747c9", "error": "#b00020", "info": "#666666", "out": "#1747c9"}


def runner_env():
    env = dict(os.environ, NO_COLOR="1", CAELIX_STDLIB=os.path.join(HOME, "stdlib"))
    bundle_ca = os.path.join(HOME, "ca-bundle.crt")
    if os.path.exists(bundle_ca):
        env.setdefault("SSL_CERT_FILE", bundle_ca)
    return env


class Shell:
    """One running caelix process (the REPL, or a program) shown in a Text widget."""

    def __init__(self, text, on_exit):
        self.text, self.on_exit = text, on_exit
        self.proc = None
        self.output = queue.Queue()
        text.mark_set("input", "end-1c")
        text.mark_gravity("input", "left")
        text.bind("<Return>", self.enter)
        text.bind("<Key>", self.guard)
        text.after(30, self.poll)

    def start(self, args, cwd=None):
        self.kill()
        self.started = time.monotonic()
        self.proc_args = args
        flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        try:
            self.proc = subprocess.Popen([CAELIX] + args, cwd=cwd, env=runner_env(), stdin=subprocess.PIPE,
                                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, creationflags=flags)
        except OSError as error:
            self.write("Cannot start caelix: %s\n" % error, "error")
            return
        threading.Thread(target=self.read, args=(self.proc,), daemon=True).start()

    def read(self, proc):
        decode = codecs.getincrementaldecoder("utf-8")("replace").decode
        while True:
            chunk = proc.stdout.read1(4096)
            if not chunk:
                break
            self.output.put((proc, decode(chunk).replace("\r\n", "\n")))
        proc.wait()
        self.output.put((proc, None))

    def poll(self):
        for _ in range(200):          # a program that prints without end must not freeze the window
            try:
                proc, data = self.output.get_nowait()
            except queue.Empty:
                break
            if proc is not self.proc:
                continue
            if data is None:
                self.proc = None
                self.on_exit(proc.returncode)
            else:
                error = data.startswith(("Runtime error", "Syntax error"))
                self.write(data, "error" if error else "out")
        self.text.after(30, self.poll)

    def write(self, data, tag="info"):
        self.text.insert("end-1c", data, tag)
        extra = int(self.text.index("end-1c").split(".")[0]) - 3000
        if extra > 0:
            self.text.delete("1.0", "%d.0" % extra)
        self.text.mark_set("input", "end-1c")
        self.text.mark_set("insert", "end-1c")
        self.text.see("end")

    def send(self, line):
        if self.proc:
            try:
                self.proc.stdin.write((line + "\n").encode("utf-8"))
                self.proc.stdin.flush()
            except OSError:
                pass

    def enter(self, event=None):
        line = self.text.get("input", "end-1c")
        self.text.insert("end-1c", "\n")
        self.text.mark_set("input", "end-1c")
        self.text.mark_set("insert", "end-1c")
        self.send(line)
        return "break"

    def guard(self, event):
        """Old output cannot be edited; typing always goes to the input line."""
        if event.state & 0x4 or event.keysym in ("Left", "Right", "Up", "Down", "Home", "End", "Prior", "Next"):
            return None
        if event.keysym == "BackSpace" and self.text.compare("insert", "<=", "input"):
            return "break"
        if self.text.compare("insert", "<", "input"):
            self.text.mark_set("insert", "end-1c")
        return None

    def kill(self):
        if self.proc:
            proc, self.proc = self.proc, None
            proc.kill()


class App:
    def __init__(self, root, path=None):
        self.root, self.path, self.pending = root, None, None
        root.geometry("900x700")
        mono = tkfont.nametofont("TkFixedFont")
        mono.configure(size=11)
        panes = tk.PanedWindow(root, orient="vertical", sashwidth=6)
        self.status = tk.Label(root, anchor="e", text="Ln 1, Col 0")
        self.status.pack(side="bottom", fill="x")
        panes.pack(fill="both", expand=True)
        self.editor = self.make_text(panes, mono, undo=True)
        output = self.make_text(panes, mono)
        panes.add(self.editor.master, height=430, stretch="always")
        panes.add(output.master, stretch="always")
        self.shell = Shell(output, self.finished)
        self.build_menu()
        self.editor.bind("<KeyRelease>", self.changed)
        self.editor.bind("<ButtonRelease>", self.changed)
        self.editor.bind("<Return>", self.newline)
        self.editor.bind("<Tab>", self.tab)
        self.editor.bind("<BackSpace>", self.backspace)
        root.protocol("WM_DELETE_WINDOW", self.quit)
        if path:
            self.load(path)
        self.title()
        self.restart()
        self.editor.focus_set()

    def make_text(self, parent, mono, **options):
        frame = tk.Frame(parent)
        text = tk.Text(frame, font=mono, wrap="none", background="white", foreground="black",
                       insertbackground="black", padx=6, **options)
        bar = tk.Scrollbar(frame, command=text.yview)
        text.configure(yscrollcommand=bar.set)
        bar.pack(side="right", fill="y")
        text.pack(side="left", fill="both", expand=True)
        for tag, colour in COLOURS.items():
            text.tag_configure(tag, foreground=colour)
        return text

    def build_menu(self):
        menu = tk.Menu(self.root)
        groups = (("File", (("New", "Ctrl+N", "<Control-n>", self.new), ("Open...", "Ctrl+O", "<Control-o>", self.open),
                            ("Save", "Ctrl+S", "<Control-s>", self.save), ("Save As...", "", None, self.save_as),
                            ("Exit", "Ctrl+Q", "<Control-q>", self.quit))),
                  ("Run", (("Run Module", "F5", "<F5>", self.run), ("Stop / Restart Shell", "F6", "<F6>", self.restart))),
                  ("Help", (("About", "", None, self.about),)))
        for name, items in groups:
            sub = tk.Menu(menu, tearoff=False)
            for label, shortcut, key, action in items:
                sub.add_command(label=label, accelerator=shortcut, command=action)
                if key:
                    handler = lambda event, f=action: (f(), "break")[1]
                    self.root.bind_all(key, handler)
                    self.editor.bind(key, handler)       # before Text's own Ctrl+O and friends
            menu.add_cascade(label=name, menu=sub)
        self.root.configure(menu=menu)

    # ---- editing
    def newline(self, event=None):
        line = self.editor.get("insert linestart", "insert")
        indent = len(line) - len(line.lstrip(" "))
        words = re.findall(r"\w+", line)
        if words and words[0] in BLOCKS:
            indent += 2
        self.editor.insert("insert", "\n" + " " * indent)
        self.editor.see("insert")
        return "break"

    def tab(self, event=None):
        self.editor.insert("insert", "  ")
        return "break"

    def backspace(self, event=None):
        before = self.editor.get("insert linestart", "insert")
        if not self.editor.tag_ranges("sel") and before and not before.strip(" ") and len(before) % 2 == 0:
            self.editor.delete("insert-2c", "insert")
            return "break"
        return None

    def changed(self, event=None):
        line, column = self.editor.index("insert").split(".")
        self.status.configure(text="Ln %s, Col %s" % (line, column))
        self.title()
        if self.pending:
            self.root.after_cancel(self.pending)
        self.pending = self.root.after(120, self.highlight)

    def highlight(self):
        self.pending = None
        source = self.editor.get("1.0", "end-1c")
        for tag in COLOURS:
            self.editor.tag_remove(tag, "1.0", "end")
        for match in TOKEN.finditer(source):
            self.editor.tag_add(match.lastgroup, "1.0+%dc" % match.start(), "1.0+%dc" % match.end())

    # ---- files
    def title(self):
        name = os.path.basename(self.path) if self.path else "Untitled"
        star = "*" if self.editor.edit_modified() else ""
        self.root.title("%s%s - Caelix IDLE" % (star, name))

    def may_discard(self):
        if not self.editor.edit_modified():
            return True
        answer = messagebox.askyesnocancel("Caelix IDLE", "Save your changes first?")
        if answer is None:
            return False
        return self.save() if answer else True

    def set_text(self, source, path):
        self.editor.delete("1.0", "end")
        self.editor.insert("1.0", source)
        self.path = path
        self.editor.edit_reset()
        self.editor.edit_modified(False)
        self.highlight()
        self.title()

    def new(self):
        if self.may_discard():
            self.set_text("", None)

    def load(self, path):
        try:
            with open(path, encoding="utf-8-sig") as f:
                self.set_text(f.read(), os.path.abspath(path))
        except (OSError, UnicodeError) as error:
            messagebox.showerror("Caelix IDLE", str(error))

    def open(self):
        if self.may_discard():
            path = filedialog.askopenfilename(filetypes=[("Caelix files", "*.clx"), ("All files", "*")])
            if path:
                self.load(path)

    def save(self):
        if not self.path:
            return self.save_as()
        try:
            with open(self.path, "w", encoding="utf-8", newline="\n") as f:
                source = self.editor.get("1.0", "end-1c")
                f.write(source if source.endswith("\n") else source + "\n")
        except OSError as error:
            messagebox.showerror("Caelix IDLE", str(error))
            return False
        self.editor.edit_modified(False)
        self.title()
        return True

    def save_as(self):
        path = filedialog.asksaveasfilename(defaultextension=".clx", filetypes=[("Caelix files", "*.clx")])
        if not path:
            return False
        self.path = path
        return self.save()

    # ---- running
    def run(self):
        if not self.save():
            return
        self.shell.write("\n=== RUN: %s ===\n" % self.path)
        self.shell.start(["-u", os.path.basename(self.path)], cwd=os.path.dirname(self.path))
        self.shell.text.focus_set()

    def restart(self):
        self.shell.write("\n=== Caelix shell ===  (a block ends with an empty line)\n")
        self.shell.start(["-u", "-p", "-i"], cwd=os.path.expanduser("~"))

    def finished(self, code):
        self.shell.write("\n[finished, exit code %d]\n" % code)
        repl = "-i" in self.shell.proc_args
        if repl and code and time.monotonic() - self.shell.started < 1:
            self.shell.write("The shell stopped at once. Press F6 to try again.\n", "error")
            return          # do not restart a shell that cannot run, over and over
        self.restart()

    def about(self):
        messagebox.showinfo("Caelix IDLE", "Caelix IDLE\nWrite a program, then press F5 to run it.")

    def quit(self):
        if self.may_discard():
            self.shell.kill()
            self.root.destroy()


def selftest():
    """Opens the real window, runs a program that asks a question, and checks the shell's text."""
    folder = tempfile.mkdtemp()
    path = os.path.join(folder, "selftest.clx")
    with open(path, "w", encoding="utf-8") as f:
        f.write('name = ask "Name? "\nif name\n  say "selftest ok", name, 6 * 7\n')
    root = tk.Tk()
    app = App(root, path)
    result = {"code": 1, "ticks": 0, "sent": False}

    def check():
        seen = app.shell.text.get("1.0", "end")
        result["ticks"] += 1
        if "Name? " in seen and not result["sent"]:
            result["sent"] = True
            app.shell.send("Zed")
        if "selftest ok Zed 42" in seen and app.editor.tag_ranges("keyword"):
            result["code"] = 0
        if result["code"] == 0 or result["ticks"] > 200:
            if result["code"]:
                sys.stderr and sys.stderr.write("selftest failed:\n" + seen)
            app.shell.kill()
            root.destroy()
        else:
            root.after(100, check)

    root.after(1500, app.run)
    root.after(1700, check)
    root.mainloop()
    return result["code"]


def main():
    if "--selftest" in sys.argv:
        sys.exit(selftest())
    root = tk.Tk()
    App(root, sys.argv[1] if len(sys.argv) > 1 else None)
    root.mainloop()


if __name__ == "__main__":
    main()
