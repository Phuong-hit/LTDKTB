# sbpipe — character device hoạt động như pipe

Bài tập lớn cuối học phần *Lập trình điều khiển thiết bị*, HK I 2026–2027.
`sbpipe` được phát triển từ driver `simplebuf` (Lab 4/Lab 5) thành một pipe
nhiều tiến trình đọc/ghi đồng thời: ring buffer, mutex, wait queue,
`O_NONBLOCK`, `poll()`.

## Cấu trúc thư mục

```
sbpipe/
├── driver/
│   ├── sbpipe.c            driver chính
│   ├── sbpipe_nolock.c     biến thể CỐ Ý LỖI: bỏ toàn bộ lock
│   ├── sbpipe_sleeplock.c  biến thể CỐ Ý LỖI: ngủ khi vẫn giữ lock
│   └── Makefile            build cả 3 module
├── tests/
│   ├── sbtest.c            bộ test case (C + pthreads), mỗi TC là một lệnh con
│   └── Makefile
├── run_tests.sh            chạy TOÀN BỘ bộ test, theo dõi dmesg, mã thoát 0 = đạt
├── logs/                   log lần chạy trên VirtualBox (run-*.log, dmesg-*.log)
├── logs-wsl/               log lần chạy trên WSL2
└── tools/                  script phụ (vm_demo.sh, wsl_fix_symvers.py)
```

## Yêu cầu

* Máy ảo Ubuntu x86-64 (Linux 7.0) **có ≥ 2 CPU** (khuyên dùng ≥ 4), hoặc
  QEMU ARM64 `virt` với `-smp ≥ 2`.
* Gói biên dịch: `sudo apt install build-essential linux-headers-$(uname -r)`

## Biên dịch

```bash
make -C driver          # -> driver/sbpipe.ko, sbpipe_nolock.ko, sbpipe_sleeplock.ko
make -C tests           # -> tests/sbtest
```

Biên dịch với `KDIR` khác (ví dụ cây kernel cho QEMU ARM64):

```bash
make -C driver KDIR=/path/to/linux ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
make -C tests CC=aarch64-linux-gnu-gcc
```

## Nạp / gỡ module thủ công

```bash
sudo insmod driver/sbpipe.ko               # capacity mặc định 4096
sudo insmod driver/sbpipe.ko capacity=256  # đổi dung lượng (64..1048576)
ls -l /dev/sbpipe*  /sys/class/sbpipe/
cat /sys/module/sbpipe/parameters/capacity
echo hello > /dev/sbpipe0 & cat /dev/sbpipe0
sudo rmmod sbpipe
```

## Chạy bộ test

```bash
sudo ./run_tests.sh                     # driver đúng, stress 60 s -> mã thoát 0
echo $?
```

Tuỳ chọn: `-t <giây>` thời gian stress TC15 (mặc định 60), `-T <giây>` cho
TC16 (mặc định 10), `-m <file.ko>` module cần kiểm thử, `-o <thư mục log>`.

Chạy từng test case riêng (module đã được nạp):

```bash
./tests/sbtest tc05 -c 4096
./tests/sbtest tc15 -c 4096 -t 60
```

### Chứng minh bộ test phát hiện lỗi thật

```bash
sudo ./run_tests.sh -m driver/sbpipe_nolock.ko    -t 60   # mong đợi: TC15/TC16 FAIL, mã thoát 1
sudo ./run_tests.sh -m driver/sbpipe_sleeplock.ko -t 60   # mong đợi: TC05/06/08/../17 FAIL, mã thoát 1
```

## Danh sách test case

| TC   | Yêu cầu được kiểm tra |
|------|------------------------|
| TC01 | Cấu trúc: /dev/sbpipe0, /dev/sbpipe1, major động, cdev, class, device |
| TC02 | Mỗi thiết bị ring buffer riêng, dung lượng = tham số `capacity` |
| TC03 | Stream: `lseek()`/`pread()`/`pwrite()` → `ESPIPE` |
| TC04 | read() có dữ liệu: ≤ số byte yêu cầu, cũ nhất trước, xóa khỏi buffer |
| TC05 | read() buffer rỗng, còn writer: ngủ cho đến khi có dữ liệu |
| TC06 | read() buffer rỗng, không còn writer: trả về 0 |
| TC07 | write() còn chỗ: lưu nhiều nhất có thể, trả về số byte đã lưu |
| TC08 | write() buffer đầy: ngủ cho đến khi reader giải phóng chỗ |
| TC09 | write() ≤ 64 byte: lưu toàn bộ một lần |
| TC10 | O_NONBLOCK: lẽ ra phải ngủ → `EAGAIN` |
| TC11 | Đang ngủ nhận tín hiệu → `-ERESTARTSYS` |
| TC12 | Con trỏ user không hợp lệ → `EFAULT`, buffer không đổi |
| TC13 | poll(): đọc được khi có dữ liệu, ghi được khi còn chỗ |
| TC14 | rmmod khi còn file mở bị từ chối; gỡ module không để lại gì |
| TC15 | Stress 4 writer + 4 reader ≥ 60 s: mỗi byte đọc đúng một lần |
| TC16 | Stress: write() ≤ 64 byte không bao giờ xen kẽ |
| TC17 | Không ngủ khi giữ lock mà phía đánh thức cần |
| TC18 | dmesg không có oops/BUG/WARNING trong toàn bộ lần chạy |

Chi tiết từng test case (điều kiện đầu, bước, kết quả mong đợi, tiêu chí) nằm
trong báo cáo cuối kỳ (mục 4), nộp riêng dưới dạng PDF.

## Ghi chú: biên dịch trên WSL2

WSL2 không có gói `linux-headers` cho kernel của Microsoft. Cách đã dùng:

```bash
# (root) tải mã nguồn đúng tag của kernel đang chạy và build với config gốc
curl -L -o k.tar.gz https://github.com/microsoft/WSL2-Linux-Kernel/archive/refs/tags/linux-msft-wsl-$(uname -r | cut -d- -f1).tar.gz
mkdir src && tar -xzf k.tar.gz -C src --strip-components=1 && cd src
apt install dwarves            # pahole, cần cho CONFIG_DEBUG_INFO_BTF
zcat /proc/config.gz > .config && make olddefconfig && make -j$(nproc)
# kernel WSL được build bằng gcc khác -> CRC modversions lệch; vá lại từ module có sẵn:
python3 /path/to/sbpipe/tools/wsl_fix_symvers.py Module.symvers
make -C /path/to/sbpipe/driver KDIR=$PWD
```
