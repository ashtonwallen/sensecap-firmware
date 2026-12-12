"""Digital Evolution (firmware/evolution_core.h): the core compiled on the PC with clang++ (skipped without it).
The hand-written ancestors copy themselves exactly; a program that computes NOT is paid for it; a parasite with no
copy loop of its own reproduces only next to a host; and a long run from the ancestor evolves: shorter genomes,
logic tasks and parasites, with the genotype bookkeeping still adding up."""
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sensecap import FIRMWARE  # noqa: E402

MAIN = r"""
#include "evolution_core.h"
#include <string>
using namespace evo;

static void check_books(const char *tag) {
  int pop = 0, sum = 0, used = 0;
  for (int i = 0; i < W.n; i++) if (W.cpu[i].len) pop++;
  for (int g = 0; g < NG; g++) if (W.gt[g].used) used++, sum += W.gt[g].count;
  printf("%s pop %d counted %d types %d used %d\n", tag, pop, sum, W.types, used);
}
static std::string genome(int i) {
  std::string s;
  for (int k = 0; k < W.cpu[i].len; k++) s += (char) ('a' + mem_of(i)[k]);
  return s;
}

int main(int argc, char **argv) {
  std::string mode = argv[1];
  W.rng = 0x2545F491u;
  uint8_t g[MAXLEN];
  if (mode == "replicate") {
    for (int a = 0; a < 2; a++) {
      W.copy_mut = W.ins_mut = W.del_mut = 0;
      int len = ancestor(a, g);
      reset(40, 30, g, len);
      int c0 = 15 * 40 + 20;
      std::string parent = genome(c0);
      long steps = 0;
      while (W.births < 2 && steps < 100000) exec(c0), steps++;
      int child = -1;
      for (int i = 0; i < W.n; i++) if (i != c0 && W.cpu[i].len) child = i;
      printf("anc %d len %d gestation %ld same %d\n", a, len, steps, child >= 0 && genome(child) == parent);
      for (int u = 0; u < 400; u++) step();
      compute_stats();
      printf("anc %d after400 pop %d types %d\n", a, W.st.pop, W.st.types);
      check_books("books");
    }
  } else if (mode == "not") {
    W.copy_mut = W.ins_mut = W.del_mut = 0;
    W.resources = false;
    uint8_t pre[] = {IO, PUSH, POP, NOP_C, NAND, IO};
    int n = 0;
    for (uint8_t v : pre) g[n++] = v;
    n += ancestor(0, g + n);
    reset(20, 20, g, n);
    int c0 = 10 * 20 + 10;
    long steps = 0;
    while (W.births < 2 && steps < 100000) exec(c0), steps++;
    printf("not tasks %x merit %.1f gt_tasks %x\n", W.cpu[c0].tasks_prev, W.cpu[c0].merit, W.gt[W.cpu[c0].gid].tasks);
    uint32_t in[3] = {0x0F123456u, 0x33ABCDEFu, 0x55000FFFu};
    printf("check not %x nand %x equ %x xor %x echo %x\n", check_tasks(~in[1], in), check_tasks(~(in[0] & in[2]), in),
           check_tasks(~(in[0] ^ in[1]), in), check_tasks(in[2] ^ in[1], in), check_tasks(in[0], in));
  } else if (mode == "parasite") {
    W.copy_mut = W.ins_mut = W.del_mut = 0;
    uint8_t para[] = {H_ALLOC, H_SEARCH, NOP_C, NOP_A, MOV_HEAD, NOP_C, H_SEARCH, NOP_B, NOP_B, MOV_HEAD, NOP_A, NOP_B};
    // alone
    reset(20, 20, para, sizeof para);
    int c0 = 10 * 20 + 10;
    for (int s = 0; s < 3000; s++) exec(c0);
    printf("alone births %llu\n", (unsigned long long) (W.births - 1));
    // next to a host
    int len = ancestor(0, g);
    reset(20, 20, para, sizeof para);
    place(c0 + 1, g, len, NIL, 1.0f, 0, 0);
    uint64_t b0 = W.births;
    long steps = 0;
    while (W.births == b0 && steps < 3000) exec(c0), steps++;
    int child = -1;
    for (int i = 0; i < W.n; i++) if (i != c0 && i != c0 + 1 && W.cpu[i].len) child = i;
    printf("with host births %llu steps %ld child_len %d same %d parasite %d host_parasite %d\n",
           (unsigned long long) (W.births - b0), steps, child >= 0 ? W.cpu[child].len : 0,
           child >= 0 && genome(child) == genome(c0), W.gt[W.cpu[c0].gid].parasite, W.gt[W.cpu[c0 + 1].gid].parasite);
  } else if (mode == "evolve") {
    W.rng = 0x9E3779B9u ^ 2654435761u;
    set_mutation(1);
    int len = ancestor(1, g);
    reset(80, 60, g, len);
    int max_par = 0, para_events = 0, task_events = 0;
    uint32_t seen = 0;
    for (int u = 0; u < 16000; u++) {
      if (!step()) { printf("extinct\n"); return 1; }
      if (u % 20 == 0) {
        compute_stats();
        max_par = std::max(max_par, W.st.parasites);
      }
      for (; seen < W.nev; seen++) {
        const Event &e = W.ev[seen % 16];
        if (!strcmp(e.text, "PARASITES")) para_events++;
        if (!strncmp(e.text, "NEW TASK", 8)) task_events++;
      }
    }
    compute_stats();
    printf("evolve pop %d mean_len %.1f tasks %x max_par %d para_events %d task_events %d mcols %d interval %u\n",
           W.st.pop, W.st.mean_len, W.st.tasks_now, max_par, para_events, task_events, W.mcols, W.m_interval);
    check_books("books");
  }
  return 0;
}
"""


@pytest.fixture(scope="module")
def core(tmp_path_factory):
    if not shutil.which("clang++"):
        pytest.skip("clang++ not on PATH")
    work = tmp_path_factory.mktemp("evo")
    (work / "main.cpp").write_text(MAIN, encoding="utf-8")
    exe = work / "evo.exe"
    r = subprocess.run(["clang++", "-std=c++17", "-O2", "-w", f"-I{FIRMWARE}", str(work / "main.cpp"), "-o", str(exe)],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stderr[-3000:]

    def run(mode: str) -> dict[str, list[str]]:
        out = subprocess.run([str(exe), mode], capture_output=True, text=True, timeout=600).stdout
        lines = {}
        for ln in out.splitlines():
            words = ln.split()
            lines.setdefault(words[0], []).append(words)
        return lines
    return run


def fields(words: list[str]) -> dict[str, str]:
    return {words[i]: words[i + 1] for i in range(len(words) - 1)}


def test_ancestors_copy_themselves_exactly(core):
    out = core("replicate")
    first = [fields(w) for w in out["anc"] if "gestation" in w]
    assert [int(f["len"]) for f in first] == [19, 50]
    for f in first:
        assert f["same"] == "1"
    assert 40 < int(first[0]["gestation"]) < 100  # about three instructions per copied instruction
    grown = [fields(w) for w in out["anc"] if "after400" in w]
    for f in grown:
        assert int(f["pop"]) == 1200 and f["types"] == "1"  # a full 40 x 30 world, all one genotype
    for w in out["books"]:
        f = fields(w)
        assert f["pop"] == f["counted"] and f["types"] == f["used"]


def test_not_task_is_rewarded(core):
    out = core("not")
    f = fields(out["not"][0])
    assert int(f["tasks"], 16) == 1 and float(f["merit"]) == 2.0
    c = fields(out["check"][0])
    assert int(c["not"], 16) & 1 and int(c["nand"], 16) & 2 and int(c["equ"], 16) & 256 and int(c["xor"], 16) & 128
    assert c["echo"] == "0"


def test_parasite_needs_a_host(core):
    out = core("parasite")
    assert fields(out["alone"][0])["births"] == "0"
    f = fields(out["with"][0])
    assert f["births"] == "1" and f["child_len"] == "12" and f["same"] == "1"
    assert f["parasite"] == "1" and f["host_parasite"] == "0"


def test_long_run_evolves(core):
    out = core("evolve")
    f = fields(out["evolve"][0])
    assert int(f["pop"]) > 4500
    assert float(f["mean_len"]) < 47  # shorter than the 50-instruction ancestor
    assert bin(int(f["tasks"], 16)).count("1") >= 5 and int(f["task_events"]) >= 5
    assert int(f["max_par"]) > 100 and int(f["para_events"]) >= 1
    assert int(f["interval"]) > 8  # the species history has filled and been halved
    b = fields(out["books"][0])
    assert b["pop"] == b["counted"] and b["types"] == b["used"]
