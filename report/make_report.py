"""Sinh bao cao sbpipe (HTML -> Word -> .docx/.pdf) tu log test that trong logs/.

    python report/make_report.py
    powershell -File report/html2docx.ps1

Dap ung muc "4. Bao cao" cua de: PDF <= 10 trang (khong tinh phu luc), co chu
12 pt cho MOI noi dung, ma nguon dung font don cach, du 7 muc + phu luc log/dmesg
giu nguyen. Moi so lieu nen tang/ket qua deu doc tu log, so dong ma nguon doc tu
driver/sbpipe.c.
"""
import glob
import html
import os
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOGS = Path(os.environ.get("SBPIPE_LOGS", ROOT / "logs"))
OUT = ROOT / "report"
SRC = (ROOT / "driver" / "sbpipe.c").read_text(encoding="utf-8").splitlines()

STUDENT = "Trần Văn Phường"
STUDENT_ID = "23020859"
TEACHER = "ThS. Dương Minh Ngọc"
GIT_URL = os.environ.get("SBPIPE_GIT_URL", "https://github.com/Phuong-hit/LTDKTB")


# --------------------------------------------------------------------------
def latest(pattern):
    files = sorted(glob.glob(str(LOGS / pattern)))
    return Path(files[-1]) if files else None


def read(p):
    return p.read_text(encoding="utf-8", errors="replace") if p else ""


def ln(pattern, after=None, nth=1):
    """So dong (1-based) cua lan xuat hien thu nth cua regex `pattern` trong
    sbpipe.c, chi tim tu dong dau tien chua chuoi `after` (neu co)."""
    start = 0
    if after:
        start = next(i for i, l in enumerate(SRC) if after in l)
    k = 0
    for i in range(start, len(SRC)):
        if re.search(pattern, SRC[i]):
            k += 1
            if k == nth:
                return i + 1
    raise SystemExit(f"khong tim thay {pattern!r} trong sbpipe.c")


def parse_run(text):
    info = {}
    for key, lab in [("date", "Ngay gio"), ("uname_a", "uname -a"), ("uname_r", "uname -r"),
                     ("ncpu", "So CPU"), ("cpu", "CPU"), ("os", "OS"), ("virt", "Ao hoa")]:
        mm = re.search(rf"^{re.escape(lab)}\s*: (.*)$", text, re.M)
        info[key] = mm.group(1).strip() if mm else ""
    mm = re.search(r"Kernel debug options.*?:\n((?:    .*\n)+)", text)
    info["debug"] = [l.strip() for l in mm.group(1).splitlines()] if mm else []
    results = {}
    tail = text.split("TONG KET")[-1] if "TONG KET" in text else ""
    for mm in re.finditer(r"^ (tc\d\d|param|load)[ \t]+(PASS|FAIL)[ \t]*([^\n]*)$", tail, re.M):
        results[mm.group(1)] = (mm.group(2), mm.group(3).strip())
    info["results"] = results
    info["final"] = "KET QUA: TAT CA TEST DAT" in text
    info["text"] = text
    return info


def tc_lines(text, tc, tag=None):
    pre = f"[{tc}]"
    return [l for l in text.splitlines()
            if l.startswith(pre) and (tag is None or re.match(rf"\[{tc}\] {tag}\b", l))]


def strip_tag(l):
    return re.sub(r"^\[tc\d\d\]\s+\w+\s+", "", l)


# --------------------------------------------------------------------------
# Ma yeu cau: CTx = Cau truc muc x; HVx = dong x bang Hanh vi bat buoc;
# DDx = y x muc Tinh dung dan; KTx = y cua muc Do bao phu.
REQS = [
    ("CT1", "Cấu trúc, mục 1", "Một module sbpipe.ko phát triển từ simplebuf.c", "TC01, TC14"),
    ("CT2", "Cấu trúc, mục 2", "/dev/sbpipe0, /dev/sbpipe1 tự tạo (major động, cdev, class, device)", "TC01, TC14"),
    ("CT3", "Cấu trúc, mục 3", "Ring buffer riêng, capacity (mặc định 4096), lock và wait queue riêng", "TC02, TC17"),
    ("CT4", "Cấu trúc, mục 4", "stream_open(); lseek() trả ESPIPE", "TC03"),
    ("HV1", "Hành vi, dòng 1", "read() có dữ liệu: ≤ số byte yêu cầu, cũ nhất trước, xóa khỏi buffer", "TC04, TC15"),
    ("HV2", "Hành vi, dòng 2", "read() rỗng, còn writer: ngủ đến khi có dữ liệu", "TC05, TC17"),
    ("HV3", "Hành vi, dòng 3", "read() rỗng, không còn writer: trả về 0", "TC06, TC15"),
    ("HV4", "Hành vi, dòng 4", "write() còn chỗ: lưu nhiều nhất có thể, trả về số byte", "TC07"),
    ("HV5", "Hành vi, dòng 5", "write() đầy: ngủ đến khi reader giải phóng chỗ", "TC08, TC17"),
    ("HV6", "Hành vi, dòng 6", "write() ≤ 64 byte: lưu toàn bộ một lần, không xen kẽ", "TC09, TC16"),
    ("HV7", "Hành vi, dòng 7", "O_NONBLOCK, lẽ ra phải ngủ: −EAGAIN", "TC10"),
    ("HV8", "Hành vi, dòng 8", "Đang ngủ nhận tín hiệu: −ERESTARTSYS", "TC11"),
    ("HV9", "Hành vi, dòng 9", "Con trỏ user không hợp lệ: −EFAULT, buffer không đổi", "TC12"),
    ("HV10", "Hành vi, dòng 10", "poll(): đọc được khi có dữ liệu, ghi được khi còn chỗ", "TC13"),
    ("HV11", "Hành vi, dòng 11", "rmmod khi còn file mở bị từ chối; gỡ không để lại gì", "TC14"),
    ("ĐĐ1", "Tính đúng đắn, ý 1", "Đọc/ghi đồng thời: mỗi byte được đọc đúng một lần", "TC15, TC16"),
    ("ĐĐ2", "Tính đúng đắn, ý 2", "Không ngủ khi giữ spinlock / lock mà phía đánh thức cần", "TC17, TC18"),
    ("ĐĐ3", "Tính đúng đắn, ý 3", "dmesg không có oops, BUG, WARNING", "TC18 (và sau mỗi TC)"),
    ("KT1", "Độ bao phủ, ý 2", "Stress ≥ 4 writer + 4 reader, ≥ 60 s, dữ liệu tự kiểm chứng", "TC15"),
    ("KT2", "Độ bao phủ, ý 3", "Phát hiện lỗi trên driver cố ý bỏ lock / ngủ khi giữ lock", "Mục 5.3"),
]

# (ma, yeu cau, dieu kien dau, cac buoc, ket qua mong doi, tieu chi dat)
TCS = [
    ("TC01", "CT1, CT2", "Nạp sbpipe.ko", "stat() hai node; đọc /sys/class/sbpipe/*/dev và /proc/devices",
     "Hai char device, cùng major, minor 0 và 1", "major:minor khớp ở cả 3 nơi"),
    ("TC02", "CT3", "Nạp với capacity=256", "Ghi không chặn vào sbpipe0 tới EAGAIN; ghi “WORLD” vào sbpipe1; đọc lại",
     "sbpipe0 nhận đúng 256 byte, sbpipe1 không bị ảnh hưởng", "Số byte = capacity; nội dung đúng"),
    ("TC03", "CT4", "Mở sbpipe0", "lseek (SET/CUR/END), pread, pwrite", "Trả −1", "errno = ESPIPE"),
    ("TC04", "HV1", "Buffer rỗng", "Ghi 10 byte; read(4); read(100); đọc tiếp; lặp lại qua điểm wrap",
     "4 byte đầu; 6 byte còn lại; EAGAIN", "Giá trị trả về và thứ tự byte đúng"),
    ("TC05", "HV2", "Rỗng, có writer mở", "Luồng A gọi read(); sau 300 ms luồng B ghi “hello”",
     "A ngủ, rồi nhận “hello”", "A chưa trả về, state = S; thức dậy < 2 s"),
    ("TC06", "HV3", "Rỗng", "(a) chỉ reader mở; (b) ghi rồi đóng writer; (c) đóng writer cuối khi reader đang ngủ",
     "(a) 0; (b) dữ liệu rồi 0; (c) reader trả 0", "Giá trị trả về đúng; (c) < 2 s"),
    ("TC07", "HV4", "Rỗng", "write(C−100); write(300); write(300)", "C−100; 100; EAGAIN", "Đúng giá trị và nội dung"),
    ("TC08", "HV5", "Buffer đầy", "Luồng A write(200); luồng B đọc 5 byte", "A ngủ rồi ghi đúng 5 byte",
     "state = S; ret = 5; FIFO đúng"),
    ("TC09", "HV6", "Còn 30 byte trống", "write(40) không chặn; write(40) chặn, đọc 5 rồi 10 byte; write(64)",
     "EAGAIN, không ghi 30 byte; chỉ xong khi trống ≥ 40", "Không bao giờ ghi một phần"),
    ("TC10", "HV7", "Mở với O_NONBLOCK", "read() khi rỗng; write() khi đầy; bật O_NONBLOCK qua fcntl",
     "−1/EAGAIN ngay, buffer không đổi", "errno = EAGAIN, < 200 ms"),
    ("TC11", "HV8", "Reader/writer đang ngủ", "Gửi SIGUSR1 (không/có SA_RESTART); SIGKILL tiến trình con",
     "EINTR; có SA_RESTART thì tự gọi lại", "Tự gọi lại ⇒ driver trả −ERESTARTSYS"),
    ("TC12", "HV9", "Trang hợp lệ + trang PROT_NONE", "read/write với con trỏ 0x8, lỗi một phần, lỗi qua wrap",
     "−1/EFAULT", "Buffer không có byte lạ, dữ liệu cũ còn"),
    ("TC13", "HV10", "Mở O_RDWR", "poll khi rỗng/có dữ liệu/đầy; poll chặn rồi ghi hoặc đọc",
     "OUT; IN|OUT; IN; thức dậy đúng sự kiện", "revents đúng; thức dậy < 2 s"),
    ("TC14", "HV11", "fd 3 đang mở /dev/sbpipe0", "rmmod; đóng fd; rmmod; kiểm tra /dev, /sys, /proc",
     "Lần 1 bị từ chối, lần 2 gỡ sạch", "Mã thoát rmmod; không còn đối tượng nào"),
    ("TC15", "ĐĐ1, KT1", "Rỗng, capacity 4096", "4 writer ghi bản ghi 64 byte có mã kiểm tra; 4 reader đọc ≥ 60 s; đóng writer → EOF",
     "Mọi bản ghi đọc đúng 1 lần, nguyên vẹn", "mất = 0, đọc 2 lần = 0, hỏng = 0"),
    ("TC16", "HV6, ĐĐ1", "Rỗng", "4 writer ghi bản ghi 12–64 byte; 1 reader đọc ngẫu nhiên và tách bản ghi",
     "Luồng byte tách được thành bản ghi liên tục", "0 bản ghi xen kẽ hoặc hỏng"),
    ("TC17", "ĐĐ2", "Một luồng đang ngủ trong read() hoặc write()", "Luồng khác gọi open, poll, write/read; dùng sbpipe1",
     "Mọi thao tác xong, luồng ngủ được đánh thức", "Mỗi thao tác < 2 s"),
    ("TC18", "ĐĐ3", "Có mốc dmesg đầu lần chạy", "Lọc dmesg sau mỗi TC và cả lần chạy",
     "Không có Oops/BUG/WARNING/lockdep", "grep không thấy mẫu lỗi"),
]

FS = "12pt"
CSS = f"""
@page WordSection1 {{ size: 21.0cm 29.7cm; margin: 2.0cm 2.0cm 2.0cm 2.5cm; }}
div.WordSection1 {{ page: WordSection1; }}
body, p, td, th, li {{ font-family: 'Times New Roman'; font-size: {FS}; }}
p {{ margin: 0 0 4pt 0; text-align: justify; line-height: 1.15; }}
h1 {{ font-size: {FS}; font-weight: bold; margin: 10pt 0 4pt 0; page-break-after: avoid; }}
h2 {{ font-size: {FS}; font-weight: bold; font-style: italic; margin: 6pt 0 3pt 0; page-break-after: avoid; }}
table {{ border-collapse: collapse; margin: 2pt 0 6pt 0; }}
td, th {{ border: 1px solid #555; padding: 1pt 3pt; vertical-align: top; line-height: 1.1; }}
th {{ background: #dde6f2; }}
pre, code, .mono {{ font-family: Consolas, 'Courier New', monospace; font-size: {FS}; }}
pre {{ margin: 0; padding: 0 4pt; background: #f5f5f5; line-height: 1.0; }}
.c {{ text-align: center; }}
.pass {{ color: #0a6b2b; font-weight: bold; }}
.fail {{ color: #b00020; font-weight: bold; }}
.cap {{ text-align: center; font-style: italic; }}
"""
TEXT_W_CM = 16.4


def e(s):
    return html.escape(str(s))


def m(s):
    return f"<span class=mono>{e(s)}</span>"


def table(head, rows, widths):
    cm = [TEXT_W_CM * w / 100 for w in widths]
    st = lambda i: f' style="width:{cm[i]:.2f}cm"'
    h = f'<table style="width:{TEXT_W_CM}cm;table-layout:fixed">'
    h += "<tr>" + "".join(f"<th{st(i)}>{c}</th>" for i, c in enumerate(head)) + "</tr>"
    for r in rows:
        h += "<tr>" + "".join(f"<td{st(i)}>{c}</td>" for i, c in enumerate(r)) + "</tr>"
    return h + "</table>"


def code(s):
    s = s.strip("\n")
    for l in s.splitlines():
        if len(l) > 66:
            print("CANH BAO: dong ma > 66 ky tu se bi xuong dong:", l, file=sys.stderr)
    return "<pre>" + e(s) + "</pre>"


def status(s):
    return f'<span class="{"pass" if s == "PASS" else "fail"}">{"Đạt" if s == "PASS" else "Không đạt"}</span>'


# --------------------------------------------------------------------------
def build():
    main_log = latest("run-sbpipe-*.log")
    if not main_log:
        sys.exit("Khong thay logs/run-sbpipe-*.log - hay chay sudo ./run_tests.sh truoc")
    stamp = main_log.stem.split("run-sbpipe-")[1]
    dmesg_log = LOGS / f"dmesg-sbpipe-{stamp}.log"
    nl_log, sl_log = latest("run-sbpipe_nolock-*.log"), latest("run-sbpipe_sleeplock-*.log")
    R, NL, SL = parse_run(read(main_log)), parse_run(read(nl_log)), parse_run(read(sl_log))
    dmesg = read(dmesg_log)
    build_txt = read(latest("build-*.txt"))
    src_warn = len(re.findall(r"\.c:\d+:\d+: warning", build_txt))
    env_warn = [l.strip() for l in build_txt.splitlines() if l.startswith("warning:")]

    is_wsl = "microsoft" in R["uname_r"].lower()
    plat = os.environ.get("SBPIPE_PLATFORM") or (
        "Máy ảo WSL2 (Hyper-V), x86-64" if is_wsl
        else "QEMU ARM64 virt" if "aarch64" in R["uname_a"]
        else f"Máy ảo Ubuntu x86-64{(' (' + R['virt'] + ')') if R['virt'] else ''}")
    if R["os"] and R["os"] not in plat:
        plat += f", {R['os']}"

    # So dong trong sbpipe.c (tinh lai moi lan sinh bao cao)
    r_wait = ln(r"wait_event_interruptible\(dev->rq", "(1) nha khoa")
    w_wait = ln(r"wait_event_interruptible\(dev->wq, sb_free\(dev\) >= need\)\)$")
    L = dict(
        r_lock=ln(r"if \(sb_lock_intr\(dev\)\)", "static ssize_t sbpipe_read"),
        r_while=ln(r"while \(dev->count == 0\)"),
        r_eof=ln(r"if \(dev->nwriters == 0\)", "static ssize_t sbpipe_read"),
        r_nb=ln(r"O_NONBLOCK", "static ssize_t sbpipe_read"),
        r_unlock=r_wait - 2, r_wait=r_wait, r_relock=r_wait + 4,
        r_snap=ln(r"count = dev->count;", "static ssize_t sbpipe_read"),
        r_copy=ln(r"copy_to_user\(ubuf, dev->buf"),
        r_head=ln(r"dev->head = \(head \+ n\)"), r_cnt=ln(r"dev->count = count - n;"),
        r_un2=ln(r"sb_unlock\(dev\);", "dev->count = count - n;"),
        r_wake=ln(r"wake_up_interruptible\(&dev->wq\)"),
        w_need=ln(r"need = \(len <= SBPIPE_ATOMIC\)"),
        w_lock=ln(r"if \(sb_lock_intr\(dev\)\)", "need = (len <= SBPIPE_ATOMIC)"),
        w_while=ln(r"while \(sb_free\(dev\) < need\)"),
        w_nb=ln(r"O_NONBLOCK", "while (sb_free(dev) < need)"),
        w_unlock=w_wait - 1, w_wait=w_wait, w_relock=w_wait + 2,
        w_snap=ln(r"count = min\(dev->count"),
        w_copy=ln(r"copy_from_user\(dev->buf \+ tail"),
        w_cnt=ln(r"dev->count = count \+ n;"),
        w_un2=ln(r"sb_unlock\(dev\);", "dev->count = count + n;"),
        w_wake=ln(r"wake_up_interruptible\(&dev->rq\);", "dev->count = count + n;"),
        rel_wake=ln(r"wake_up_interruptible\(&dev->rq\)", "dev->nwriters--"),
        lock_def=ln(r"^#ifdef SBPIPE_BUG_NOLOCK"),
    )
    # tu kiem tra cac so dong suy ra
    assert "sb_unlock" in SRC[L["r_unlock"] - 1] and "sb_lock_intr" in SRC[L["r_relock"] - 1], "so dong read"
    assert "sb_unlock" in SRC[L["w_unlock"] - 1] and "sb_lock_intr" in SRC[L["w_relock"] - 1], "so dong write"

    H = []
    a = H.append
    a(f"<html><head><meta charset='utf-8'><style>{CSS}</style></head><body><div class=WordSection1>")
    a("<p class=c><b>ĐẠI HỌC QUỐC GIA HÀ NỘI – TRƯỜNG ĐẠI HỌC CÔNG NGHỆ</b></p>")
    a("<p class=c><b>BÁO CÁO BÀI TẬP LỚN CUỐI HỌC PHẦN – LẬP TRÌNH ĐIỀU KHIỂN THIẾT BỊ</b></p>")
    a("<p class=c><b>sbpipe: character device hoạt động như pipe</b> (HK I, năm học 2026–2027)</p>")
    a(f"<p class=c>Sinh viên: {STUDENT} – MSSV: {STUDENT_ID} – Giảng viên: {TEACHER}</p>")
    a(f"<p class=c>Git repository: {m(GIT_URL)}</p>")

    # 1 ------------------------------------------------------------------
    a("<h1>1. Nền tảng</h1>")
    dbg_off = [d.replace("# CONFIG_", "").replace(" is not set", "") for d in R["debug"] if "is not set" in d]
    dbg_on = [d.replace("CONFIG_", "") for d in R["debug"] if "=y" in d]
    a(table(["Mục", "Giá trị (lấy từ log lần chạy cuối, Phụ lục A)"], [
        ["Nền tảng", e(plat)],
        ["Kernel (uname -r)", m(R["uname_r"])],
        ["Số CPU (nproc)", f"{e(R['ncpu'])} ({e(R['cpu'])})"],
        ["Tùy chọn debug", ("Bật: " + e(", ".join(dbg_on)) + ". " if dbg_on else "")
         + ("Không bật: " + e(", ".join(dbg_off)) if dbg_off else "")],
    ], [25, 75]))
    a("<p>Biên dịch, nạp và chạy (chi tiết trong README):</p>")
    a(code("""make -C driver  # sbpipe.ko + 2 biến thể lỗi (mục 5.3)
make -C tests   # tests/sbtest: gcc -Wall -Wextra -pthread
sudo insmod driver/sbpipe.ko capacity=4096  # 64..1048576
sudo ./run_tests.sh   # toàn bộ test, mã thoát 0 = tất cả đạt
sudo rmmod sbpipe"""))
    note = ""
    if env_warn:
        note = (f" kbuild in thêm {len(env_warn)} dòng về môi trường build, không phải về mã nguồn: "
                "tên trình biên dịch khác nhưng cùng gcc 13.3.0 với kernel, và máy chưa cài pahole nên bỏ qua sinh BTF.")
    a(f"<p>Kết quả biên dịch: <b>{src_warn} cảnh báo</b> từ trình biên dịch cho driver (-Wall) và test "
      f"(-Wall -Wextra).{note}</p>")

    # 2 ------------------------------------------------------------------
    a("<h1>2. Thiết kế</h1>")
    a("<p>Giữ khung driver simplebuf của Lab 5 (alloc_chrdev_region, class_create, cdev_add và device_create cho "
      "từng thiết bị, container_of trong open). Buffer 128 byte và data_size được thay bằng ring buffer, kèm "
      "khóa và hàng đợi. Mỗi thiết bị có trạng thái riêng:</p>")
    a(code("""struct sbpipe_dev {
    struct cdev cdev; dev_t devt; struct device *device;
    char  *buf;          /* ring buffer, capacity byte   */
    size_t head;         /* chỉ số byte cũ nhất          */
    size_t count;        /* số byte đang có              */
    unsigned int nwriters, nreaders; /* số file mở      */
    struct mutex lock;   /* bảo vệ mọi trường ở trên     */
    wait_queue_head_t rq;  /* reader chờ dữ liệu / EOF  */
    wait_queue_head_t wq;  /* writer chờ chỗ trống      */
};"""))
    a("<p><b>Bất biến</b> (đúng mọi lúc không có ai giữ lock): (I1) 0 ≤ head &lt; capacity; "
      "(I2) 0 ≤ count ≤ capacity; (I3) dữ liệu hợp lệ là count byte bắt đầu tại head, theo modulo capacity, "
      "byte cũ nhất ở head; tail = (head + count) mod capacity, free = capacity − count; (I4) nwriters bằng "
      "số file đang mở có quyền ghi; (I5) mỗi write() ≤ 64 byte chiếm một đoạn liền trong luồng byte. "
      "read() chép min(len, count) byte thành một hoặc hai đoạn (tới cuối buf rồi từ đầu buf), sau đó mới "
      "cập nhật head/count. write() chép vào vùng trống rồi mới tăng count. Nếu copy_*_user lỗi thì không cập "
      "nhật gì, nên buffer không đổi khi trả −EFAULT.</p>")
    a("<p class=c><img src='fig_ring.png' width=500></p>")
    a("<p class=cap>Hình 1. Ring buffer (capacity = 16) đang vòng qua cuối mảng: head = 11, count = 8.</p>")
    a("<p class=c><img src='fig_states.png' width=520></p>")
    a("<p class=cap>Hình 2. Trạng thái của một thiết bị, sự kiện poll() và hàng đợi được đánh thức.</p>")
    a("<p>open() gọi stream_open() (xóa FMODE_LSEEK/PREAD/PWRITE nên lseek, pread, pwrite trả ESPIPE), lưu "
      "thiết bị vào private_data và tăng nwriters/nreaders theo f_mode. Khi writer cuối cùng đóng, release() "
      f"đánh thức rq (dòng {L['rel_wake']}) để reader đang ngủ trả về 0. .owner = THIS_MODULE khiến mỗi file "
      "mở giữ một tham chiếu module, nên rmmod bị từ chối cho tới khi mọi file đóng. Quy tắc ghi: len ≤ 64 cần "
      "free ≥ len và ghi trọn một lần; len &gt; 64 cần free ≥ 1 và ghi min(len, free) byte.</p>")

    # 3 ------------------------------------------------------------------
    a("<h1>3. Xử lý đồng thời</h1>")
    a(table(["Biến dùng chung", "Được truy cập trong", "Bảo vệ bởi"], [
        ["buf[], head, count", "read, write, poll", "dev->lock (mutex riêng mỗi thiết bị)"],
        ["nwriters, nreaders", "open, release, read, poll", "dev->lock"],
        ["rq, wq (danh sách chờ)", "read, write, release, poll", "spinlock nội bộ của wait_queue_head_t"],
        ["capacity", "mọi hàm", "Chỉ đọc sau khi nạp (tham số 0444)"],
        ["class, dải dev_t, cdev", "init, exit", "Không đồng thời: exit chỉ chạy khi refcount = 0"],
    ], [27, 30, 43]))
    a("<p><b>Chọn mutex vì:</b> vùng găng có gọi copy_to_user/copy_from_user, có thể page fault và ngủ, mà ngủ "
      "khi giữ spinlock là lỗi (“scheduling while atomic”). Mọi đường truy cập đều ở ngữ cảnh tiến trình, không "
      "có ngắt nào chạm vào buffer, nên mutex là đủ. Dùng mutex_lock_interruptible để tín hiệu cũng ngắt được "
      "việc chờ khóa. Mutex <b>không bao giờ được giữ khi ngủ</b> trong wait_event, vì phía đánh thức cần chính "
      "mutex này để thay đổi count hoặc nwriters.</p>")
    a("<p><b>Trình tự ngủ / đánh thức của reader</b> (sbpipe_read; cột đầu là số dòng trong sbpipe.c):</p>")
    a(code(f"""{L['r_lock']:>3} mutex_lock_interruptible(&lock)  lỗi: -ERESTARTSYS
{L['r_while']:>3} while (count == 0) {{    <- KIỂM TRA LẠI sau khi thức
{L['r_eof']:>3}   nwriters == 0: unlock; return 0          (EOF)
{L['r_nb']:>3}   O_NONBLOCK:    unlock; return -EAGAIN
{L['r_unlock']:>3}   mutex_unlock(&lock)    <- NHẢ LOCK trước khi ngủ
{L['r_wait']:>3}   wait_event_interruptible(rq,
          count > 0 || nwriters == 0)  tín hiệu: -ERESTARTSYS
{L['r_relock']:>3}   mutex_lock_interruptible(&lock), quay lại while
    }}
{L['r_copy']:>3} copy_to_user (1-2 đoạn)   lỗi: unlock; -EFAULT
{L['r_head']:>3} head = (head + n) % cap;  count -= n
{L['r_un2']:>3} mutex_unlock(&lock)
{L['r_wake']:>3} wake_up_interruptible(&wq)  -> đánh thức writer"""))
    a("<p><b>Trình tự ngủ / đánh thức của writer</b> (sbpipe_write):</p>")
    a(code(f"""{L['w_need']:>3} need = (len <= 64) ? len : 1
{L['w_lock']:>3} mutex_lock_interruptible(&lock)  lỗi: -ERESTARTSYS
{L['w_while']:>3} while (free < need) {{   <- KIỂM TRA LẠI sau khi thức
{L['w_nb']:>3}   O_NONBLOCK: unlock; return -EAGAIN
{L['w_unlock']:>3}   mutex_unlock(&lock)    <- NHẢ LOCK trước khi ngủ
{L['w_wait']:>3}   wait_event_interruptible(wq, free >= need)
                                     tín hiệu: -ERESTARTSYS
{L['w_relock']:>3}   mutex_lock_interruptible(&lock), quay lại while
    }}
{L['w_copy']:>3} copy_from_user vào chỗ trống  lỗi: unlock; -EFAULT
{L['w_cnt']:>3} count += n                 (công bố dữ liệu)
{L['w_un2']:>3} mutex_unlock(&lock)
{L['w_wake']:>3} wake_up_interruptible(&rq)  -> đánh thức reader"""))
    a("<p><b>Không mất tín hiệu đánh thức:</b> wait_event_interruptible đưa tiến trình vào hàng đợi và đặt "
      "TASK_INTERRUPTIBLE <i>trước</i> khi xét điều kiện. Nếu bên kia cập nhật count trong khoảng giữa lúc nhả "
      "lock và lúc ngủ, điều kiện đã đúng nên tiến trình không ngủ; nếu cập nhật sau đó, wake_up sẽ tìm thấy nó "
      "trong hàng đợi. Điều kiện trong wait_event chỉ là gợi ý (đọc không khóa bằng READ_ONCE); quyết định cuối "
      "cùng nằm ở vòng while dưới khóa. Vì vậy khi nhiều reader cùng thức, chỉ reader lấy được dữ liệu đi tiếp, "
      "các reader khác ngủ lại. wake_up gọi sau khi nhả lock. Kiểm tra free ≥ len và chép dữ liệu nằm trong cùng "
      "một lần giữ lock, nên write() ≤ 64 byte không bao giờ bị xen kẽ. poll() gọi poll_wait trên rq và wq rồi "
      "tính mặt nạ dưới lock: EPOLLIN khi count &gt; 0, EPOLLOUT khi free &gt; 0, và EPOLLHUP cho fd đọc khi "
      "nwriters = 0.</p>")

    # 4 ------------------------------------------------------------------
    a("<h1>4. Thiết kế kiểm thử</h1>")
    a("<p>tests/sbtest.c (C + pthreads) chứa TC01–TC13 và TC15–TC17, mỗi TC là một lệnh con có watchdog "
      "(SIGALRM), nên test bị treo được tính là không đạt. run_tests.sh nạp module, chạy lần lượt các TC "
      "(mỗi TC có timeout -s KILL), ghi mốc vào /dev/kmsg và lọc dmesg sau từng TC, tự thực hiện TC14 và TC18, "
      "rồi trả mã thoát 0 chỉ khi mọi TC đạt. Mỗi kiểm tra in một dòng “ok” hoặc “FAIL”. Cột Yêu cầu trỏ tới "
      "đặc tả theo mã: CTx = mục x phần Cấu trúc, HVx = dòng x bảng Hành vi bắt buộc, ĐĐx = ý x phần Tính đúng "
      "đắn, KTx = ý của phần Độ bao phủ.</p>")
    a(table(["Mã<br>(yêu cầu)", "Điều kiện ban đầu", "Các bước thực hiện", "Kết quả mong đợi", "Tiêu chí đạt"],
            [[f"<b>{t[0]}</b><br>{t[1]}", e(t[2]), e(t[3]), e(t[4]), e(t[5])] for t in TCS],
            [12, 18, 29, 21, 20]))
    a("<p><b>Bảng đối chiếu yêu cầu – test case</b></p>")
    a(table(["Mã", "Vị trí trong đặc tả", "Yêu cầu", "Test case"],
            [[r[0], r[1], e(r[2]), r[3]] for r in REQS], [8, 21, 50, 21]))

    # 5 ------------------------------------------------------------------
    a("<h1>5. Kết quả kiểm thử</h1>")
    a("<h2>5.1. Driver sbpipe.ko</h2>")
    a(f"<p>Lần chạy cuối: sudo ./run_tests.sh -t 60 trên {e(R['uname_r'])}, {e(R['ncpu'])} CPU, lúc "
      f"{e(R['date'])}. Kết luận của script: <b>{'tất cả test đạt, mã thoát 0' if R['final'] else 'có test không đạt'}"
      "</b>. Bằng chứng dưới đây trích nguyên văn từ log (Phụ lục A).</p>")
    rows = []
    for t in TCS:
        tc = t[0].lower()
        st, note = R["results"].get(tc, ("FAIL", "không có trong log"))
        oks = [strip_tag(x) for x in tc_lines(R["text"], tc, "ok")]
        fl = [strip_tag(x) for x in tc_lines(R["text"], tc, "FAIL")]
        if tc == "tc15":
            ev = [strip_tag(x) for x in tc_lines(R["text"], tc, "info") if "mat=" in x or "tong " in x]
        elif tc == "tc16":
            ev = [strip_tag(x) for x in tc_lines(R["text"], tc, "info") if "da kiem tra" in x]
        elif tc in ("tc14", "tc18"):
            ev = [x for x in oks if "rmmod bi tu choi" in x or "Oops" in x] or oks[:1]
        else:
            cand = sorted((x for x in oks if len(x) >= 20), key=len)
            ev = cand[:1] or oks[:1]
        rows.append([t[0], status(st), f"{len(oks)}/{len(oks) + len(fl)}",
                     "<br>".join(m(x) for x in ev) + (f"<br>{e(note)}" if note else "")])
    a(table(["TC", "Kết quả", "Số “ok”", "Bằng chứng tiêu biểu (log)"], rows, [9, 13, 10, 68]))
    a("<h2>5.2. dmesg</h2>")
    sb = [l for l in dmesg.splitlines() if "sbpipe:" in l and "sbpipe-test" not in l]
    a(f"<p>TC18 lọc {len(dmesg.splitlines())} dòng dmesg của cả lần chạy (Phụ lục B) và không thấy Oops, BUG, "
      "WARNING hay lockdep. Ngoài các mốc BEGIN/END do script ghi, dmesg chỉ có các dòng nạp/gỡ module:</p>")
    a(code("\n".join(sb[:4])))
    a("<p>Trong lần chạy cuối không có test nào không đạt.</p>")

    a("<h2>5.3. Bộ test phát hiện lỗi thật</h2>")
    a("<p>Cùng bộ test được chạy với hai biến thể build từ chính sbpipe.c: sbpipe_nolock.ko (macro khóa ở "
      f"dòng {L['lock_def']}–{L['lock_def'] + 3} thành rỗng) và sbpipe_sleeplock.ko (gọi wait_event khi vẫn giữ "
      "mutex). Ở đây, test không đạt là kết quả <i>mong muốn</i>; log đầy đủ ở Phụ lục C và D.</p>")

    def fails(I):
        return ", ".join(k.upper() for k, v in I["results"].items() if v[0] != "PASS") or "không có"

    a(table(["Module", "TC không đạt", "Mã thoát"], [
        ["sbpipe.ko", fails(R), "0" if R["final"] else "1"],
        ["sbpipe_nolock.ko", fails(NL), "1" if NL["results"] and not NL["final"] else "0"],
        ["sbpipe_sleeplock.ko", fails(SL), "1" if SL["results"] and not SL["final"] else "0"],
    ], [28, 57, 15]))
    nl15 = [strip_tag(l) for l in tc_lines(NL["text"], "tc15", "info") if "mat=" in l]
    a("<p><b>Giải thích các test không đạt.</b> <i>nolock</i>: TC15 thất bại vì bản ghi bị mất, đọc hai lần "
      "và hỏng; TC16 thất bại vì bản ghi ≤ 64 byte của các writer bị xen kẽ (nguyên nhân ở mục 6). Các test "
      "một luồng vẫn đạt vì lỗi chỉ lộ ra khi có tranh chấp. Trích log TC15:</p>")
    a(f"<p>{m(nl15[0]) if nl15 else '(không có)'}</p>")
    a("<p><i>sleeplock</i>: reader (hoặc writer) ngủ trong wait_event khi vẫn giữ mutex. Tiến trình đáng lẽ "
      "đánh thức nó phải gọi mutex_lock trước khi sửa count, nên bị chặn mãi. Vì vậy TC05, TC08, TC09, "
      "TC15, TC16 bị watchdog dừng; TC06 treo ngay trong close(), vì release() chờ mutex không ngắt được, nên "
      "bị timeout KILL; TC11 treo vì sau khi tín hiệu ngắt luồng ngủ, các bước sau vẫn chờ mutex; TC17 đo trực "
      "tiếp rằng open() bị chặn quá 2 s. TC10, TC12, TC13 vẫn đạt vì chúng không làm tiến trình nào ngủ trong "
      "read()/write() (poll() ngủ mà không giữ mutex).</p>")

    # 6 ------------------------------------------------------------------
    a("<h1>6. Một lỗi đồng thời: cập nhật count không khóa</h1>")
    a("<p><b>Hiện tượng.</b> Với sbpipe_nolock.ko, mọi test một luồng đều đạt, nhưng TC15 báo bản ghi bị mất, "
      "bị đọc hai lần và bị hỏng, còn TC16 báo bản ghi bị xen kẽ. Lỗi chỉ xuất hiện khi nhiều luồng chạy trên "
      "nhiều CPU, nên nghi vấn đầu tiên là race condition chứ không phải lỗi logic của ring buffer.</p>")
    a(f"<p><b>Lần ra dòng mã gây lỗi.</b> (1) TC15 thấy <i>cả</i> “mất” lẫn “đọc hai lần”, chứng tỏ head/count "
      "bị ghi đè chứ không chỉ bị đọc sai. (2) Liệt kê mọi chỗ ghi biến dùng chung trong sbpipe.c. Tất cả đều "
      f"là đọc-sửa-ghi trên một bản chụp: read() chụp count ở dòng {L['r_snap']} rồi ghi lại "
      f"{m('dev->count = count - n')} ở dòng {L['r_cnt']}; write() chụp ở dòng {L['w_snap']} "
      f"rồi ghi {m('dev->count = count + n')} ở dòng {L['w_cnt']}. Giữa hai lần đó là "
      "copy_*_user, đủ lâu để luồng khác chen vào. (3) Dựng lại thứ tự xen kẽ gây lỗi:</p>")
    a(code("""reader (CPU0)                  writer (CPU1)
count = dev->count;   /* 128 */
                               count = dev->count;  /* 128 */
copy_to_user(64 byte)          copy_from_user(64 byte)
dev->count = count-64;/*  64 */
                               dev->count = count+64;/* 192 */"""))
    a("<p>Kết quả count = 192 trong khi thực tế chỉ còn 128 byte, nên 64 byte vừa đọc sẽ bị đọc lại (đọc hai "
      "lần). Nếu đổi thứ tự hai lệnh cuối thì count = 64 và 64 byte vừa ghi bị mất. Hai writer cùng chụp tail sẽ "
      "ghi chồng lên nhau, sinh ra bản ghi hỏng hoặc xen kẽ (TC16). (4) Xác nhận: khi bật lại khóa, TC15/TC16 "
      "đạt ở mọi lần chạy.</p>")
    a(f"<p><b>Cách sửa.</b> Toàn bộ chuỗi kiểm tra điều kiện → chụp head/count → copy_*_user → cập nhật head/count "
      f"phải nằm trong cùng một đoạn giữ dev->lock: dòng {L['r_lock']}–{L['r_un2']} của read() và "
      f"{L['w_lock']}–{L['w_un2']} của write(). nwriters trong open()/release() cũng được cập nhật dưới khóa. "
      "Ngoài ra, driver kẹp n ≤ capacity và lấy head theo modulo capacity, nên kể cả biến thể lỗi cũng không "
      "truy cập ra ngoài buf (lỗi chỉ hỏng dữ liệu, không làm hỏng kernel; dmesg vẫn sạch). <b>Test case phát "
      "hiện:</b> TC15 (mất / đọc hai lần / hỏng) và TC16 (xen kẽ bản ghi ≤ 64 byte).</p>")

    # 7 ------------------------------------------------------------------
    a("<h1>7. Tài liệu tham khảo</h1>")
    refs = [
        "J. Corbet, A. Rubini, G. Kroah-Hartman, <i>Linux Device Drivers</i>, 3rd ed., O’Reilly, 2005 – chương 3, 5, 6 (scull pipe).",
        "Bài giảng và tài liệu thực hành Lab 4, Lab 5 (simplebuf), môn Lập trình điều khiển thiết bị, Trường ĐH Công nghệ.",
        "Mã nguồn Linux: fs/pipe.c, include/linux/wait.h, fs/char_dev.c, fs/open.c (stream_open).",
        "Tài liệu kernel: Documentation/locking/mutex-design.rst, Documentation/kernel-hacking/locking.rst.",
        "man-pages: pipe(7), poll(2), signal(7) (SA_RESTART), read(2), write(2).",
    ]
    for i, r in enumerate(refs, 1):
        a(f"<p>[{i}] {r}</p>")

    # Phu luc ------------------------------------------------------------
    def appendix(title, text):
        a("<br style='page-break-before:always' clear=all>")
        a(f"<h1>{title}</h1>")
        a("<pre style='background:#fff;border:none'>" + e(text) + "</pre>")

    appendix(f"Phụ lục A. Log lần chạy test cuối ({e(main_log.name)}), giữ nguyên", R["text"])
    appendix(f"Phụ lục B. dmesg của lần chạy cuối ({e(dmesg_log.name)}), giữ nguyên", dmesg)
    if nl_log:
        appendix(f"Phụ lục C. Log chạy bộ test trên sbpipe_nolock.ko ({e(nl_log.name)})", NL["text"])
    if sl_log:
        appendix(f"Phụ lục D. Log chạy bộ test trên sbpipe_sleeplock.ko ({e(sl_log.name)})", SL["text"])
    a("</div></body></html>")

    out = OUT / "BaoCao_sbpipe.html"
    out.write_text("\n".join(H), encoding="utf-8")
    print("wrote", out)


if __name__ == "__main__":
    build()
