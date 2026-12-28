#!/usr/bin/env bash
# Chạy lần lượt mọi chương trình test được truyền vào, không dừng khi có test sai, rồi tổng kết ở cuối.
# Được gọi bởi make test. Toàn bộ những gì từng chương trình in ra nằm trong build/test_logs/<tên>.log.

LOG_DIR=build/test_logs
mkdir -p "$LOG_DIR"
passed=0
failed=()

for program in "$@"; do
    name=$(basename "$program")
    log="$LOG_DIR/$name.log"
    "./$program" > "$log" 2>&1
    code=$?
    if [ $code -eq 0 ]; then
        echo "  passed  $name"
        passed=$((passed + 1))
        continue
    fi
    failed+=("$name")
    echo "  failed  $name"
    # Không có dòng FAIL nghĩa là chương trình dừng giữa chừng: in mã thoát và vài dòng cuối để biết nó dừng ở đâu
    if ! grep -a '^FAIL' "$log" | sed 's/^/          /' | grep .; then
        echo "          dừng giữa chừng, mã thoát $code"
        tail -n 3 "$log" | sed 's/^/          /'
    fi
done

echo
echo "Kết quả: $passed passed, ${#failed[@]} failed"
if [ ${#failed[@]} -gt 0 ]; then
    echo "Failed: ${failed[*]}"
    echo "Xem chi tiết trong $LOG_DIR/<tên>.log"
    exit 1
fi
