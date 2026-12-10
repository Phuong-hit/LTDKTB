"""Ve hinh cho bao cao: (1) ring buffer, (2) may trang thai cua mot thiet bi."""
import sys
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch, Rectangle, FancyArrowPatch

OUT = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).parent)
plt.rcParams["font.family"] = "Times New Roman"

INK = "#1f2937"
DATA = "#93c5fd"
FREE = "#f3f4f6"
ACC = "#1d4ed8"


def ring():
    fig, ax = plt.subplots(figsize=(7.4, 2.4), dpi=200)
    n = 16
    used = set(range(11, 16)) | set(range(0, 3))  # head=11, count=8 -> wrap
    for i in range(n):
        ax.add_patch(Rectangle((i, 0), 1, 1, fc=DATA if i in used else FREE, ec=INK, lw=1))
        ax.text(i + .5, -.35, str(i), ha="center", va="center", fontsize=8, color="#6b7280")
    for i, ch in zip(list(range(11, 16)) + [0, 1, 2], "ABCDEFGH"):
        ax.text(i + .5, .5, ch, ha="center", va="center", fontsize=11, color=INK)

    def arrow(x, label, color):
        ax.annotate("", xy=(x + .5, 1.05), xytext=(x + .5, 1.75),
                    arrowprops=dict(arrowstyle="-|>", color=color, lw=1.6))
        ax.text(x + .5, 1.95, label, ha="center", va="bottom", fontsize=10, color=color)

    arrow(11, "head = 11\n(byte cũ nhất, read() lấy từ đây)", ACC)
    arrow(3, "tail = (head+count) % cap = 3\n(write() ghi vào đây)", "#b45309")
    ax.text(n + .3, .5, "capacity = 16\ncount = 8\nfree = 8", va="center", fontsize=10, color=INK)
    ax.set_xlim(-.3, n + 3.2)
    ax.set_ylim(-.7, 3.0)
    ax.axis("off")
    fig.tight_layout()
    fig.savefig(OUT / "fig_ring.png", bbox_inches="tight")
    plt.close(fig)


def states():
    fig, ax = plt.subplots(figsize=(7.4, 3.6), dpi=200)
    boxes = {
        "EMPTY": (0.6, 1.6, "RỖNG\ncount = 0", "POLLOUT\nread(): ngủ / EAGAIN /\n0 nếu nwriters = 0"),
        "PART": (4.0, 1.6, "CÓ DỮ LIỆU\n0 < count < cap", "POLLIN | POLLOUT\nread(), write() không ngủ\n(write ≤64 B ngủ nếu free < len)"),
        "FULL": (7.4, 1.6, "ĐẦY\ncount = cap", "POLLIN\nwrite(): ngủ / EAGAIN"),
    }
    w, h = 2.4, 1.0
    for x, y, title, note in boxes.values():
        ax.add_patch(FancyBboxPatch((x, y), w, h, boxstyle="round,pad=0.05,rounding_size=0.15",
                                    fc="#eff6ff", ec=ACC, lw=1.6))
        ax.text(x + w / 2, y + h / 2, title, ha="center", va="center", fontsize=11, color=INK, weight="bold")
        ax.text(x + w / 2, y - .15, note, ha="center", va="top", fontsize=8.5, color="#374151")

    def arc(x1, x2, y, rad, label, color, ly):
        ax.add_patch(FancyArrowPatch((x1, y), (x2, y), connectionstyle=f"arc3,rad={rad}",
                                     arrowstyle="-|>", mutation_scale=14, lw=1.4, color=color))
        ax.text((x1 + x2) / 2, ly, label, ha="center", va="center", fontsize=9, color=color)

    blue, orange = ACC, "#b45309"
    arc(3.05, 3.95, 2.45, -0.5, "write(n)\nwake_up(rq)", blue, 3.15)
    arc(6.45, 7.35, 2.45, -0.5, "write() lấp đầy\nwake_up(rq)", blue, 3.15)
    arc(3.95, 3.05, 1.75, -0.5, "read() lấy hết\nwake_up(wq)", orange, 1.05 + .0)
    arc(7.35, 6.45, 1.75, -0.5, "read(n)\nwake_up(wq)", orange, 1.05)
    ax.text(5.2, 3.75, "write()/read() giữ nguyên trạng thái CÓ DỮ LIỆU khi 0 < count' < cap",
            ha="center", fontsize=9, color="#6b7280")
    ax.set_xlim(0.2, 10.2)
    ax.set_ylim(-.1, 4.0)
    ax.axis("off")
    fig.tight_layout()
    fig.savefig(OUT / "fig_states.png", bbox_inches="tight")
    plt.close(fig)


ring()
states()
print("ok", OUT)
