# STYLE.md — Phong cách code C của hienluong (IT4062)

Tổng hợp từ **25 bài AC** (trên 58 lần nộp, 23 bài) trong `data/netjudge.db`, đọc ngày 10/12/2026.
Nguồn chính: tcp-echo, tcp-accept-close, tcp-send-file, tcp-client-stdin, select-echo, select-two-ports,
select-stdin-relay, thread-echo, thread-client, tcp-read-block, io-sscanf-parse, io-strtod-check.

Cách dùng: khi bắt đầu BTL, chép khung ở mục 3, giữ nguyên quy ước ở mục 1–2. Mục 5 là danh sách lỗi
bạn đã từng mắc, nên đọc lướt trước khi nộp hoặc debug.

> Lưu ý: các dòng `// TODO: ...` trong code nộp là của đề bài, không phải của bạn, nên đã bỏ khỏi thống kê.
> Mục nào ghi "(suy ra)" là suy đoán từ ít mẫu. Phong cách ở project lớn có thể khác bài luyện thi.

---

## 1. Quy ước định dạng

| Mục | Bạn đang dùng | Ghi chú |
|---|---|---|
| Thụt lề | **4 dấu cách**, không bao giờ dùng tab | 0 dòng tab trong 25 bài |
| Ngoặc nhọn | Kiểu K&R: `{` cùng dòng với `if/for/while/hàm` | Không có `{` đứng riêng một dòng |
| `else` | **Xuống dòng riêng**: `}` rồi dòng sau `else {` (14 lần, 0 lần `} else`) | Xem ví dụ dưới |
| `if` một lệnh | Viết một dòng khi lệnh là `break`, `continue`, `return`, `exit`: `if (bytes_recv <= 0) break;` | Còn lại luôn dùng `{}` |
| Dấu `*` con trỏ | Dính vào tên ở khai báo (`char *buffer`, `int *arg`), dính vào kiểu ở ép kiểu (`(struct sockaddr*)&addr`, `*(int*)arg`) | Có chỗ lẫn `int* arg`, nên chọn một kiểu và giữ |
| Chữ ký main | `int main(int argc, char *argv[])` | Bài stdio thuần: `int main(void)` |
| Hằng số | `#define MAX_BUFFER 1024` (hoặc 4096), viết hoa | Đặt ngay sau `#include`, không có dòng trống |
| Kiểu bool | `#include <stdbool.h>` rồi `bool`, `true`, `false` | Dùng cho cờ (`is_first`, `done`, `skipping`) |
| Biến vòng lặp | Khai báo trong `for`: `for (int i = 0; ...)` | |
| Kết thúc file | `return 0;` ở cuối main | |

Ví dụ `else` đúng kiểu của bạn:

```c
if (bytes_recv > 0) {
    send(client, buffer, bytes_recv, 0);
}
else {
    close(client);
    number_of_clients--;
}
```

### Thứ tự `#include`

Gần như cố định, theo nhóm từ chuẩn đến hệ thống:

```c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>      // chỉ khi cần bool
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>   // chỉ khi dùng select
#include <pthread.h>      // chỉ khi dùng thread
```

---

## 2. Quy ước đặt tên và cách viết

**Đặt tên: `snake_case`, tên đầy đủ, dài chút cũng được.** Không viết tắt khó đoán.

| Vai trò | Tên bạn hay dùng |
|---|---|
| Socket lắng nghe | `listener` |
| Socket của client (trong server) | `client`, `client_socket` |
| Socket phía client | `client_socket` (hoặc `client` ở bài select) |
| Địa chỉ | `addr` |
| Buffer nhận/gửi | `buffer`; hằng `MAX_BUFFER` |
| Số byte nhận / gửi / đọc | `bytes_recv`, `bytes_send`, `bytes_read` |
| Danh sách client | `clients[]`, `client_list[]` |
| Số client hiện tại | `number_of_client`, `number_of_clients` |
| Số fd lớn nhất cho select | `max_fd` |
| Tập fd | `read_fds` |
| Kết quả `select` | `active` hoặc `activity` |
| Luồng | `thread`, `recv_thread`; hàm luồng `handle_client`, `handle_recv_message` |
| Đối số cho luồng | `arg` (kiểu `int *`, cấp phát bằng `malloc`) |
| Cờ bool | `is_first`, `done`, `skipping` |

**Hàm:** tên động từ, `snake_case`: `add_client`, `remove_client`, `is_valid_id`, `is_valid_grade`.
Hàm kiểm tra trả về `bool` và đặt tên bắt đầu bằng `is_`.

**Bố cục chương trình:**

1. `#include`, rồi `#define`.
2. Biến toàn cục, chỉ khi thật sự dùng chung giữa các luồng (`clients[]`, `lock`, `number_of_client`).
3. Khai báo trước hàm nếu cần (`void *handle_client(void *arg);`).
4. Các hàm phụ nhỏ (thêm/xóa client, kiểm tra hợp lệ).
5. `main`, kiểm tra `argc` đầu tiên.
6. Hàm luồng viết sau `main` nếu có khai báo trước, hoặc trước `main` nếu không.

**Comment:**
- Dùng `//` hoàn toàn, không dùng `/* */`.
- Viết ngắn, giải thích *tại sao*, không giải thích dòng hiển nhiên. Ví dụ bạn đã viết:
  `// listening socket chi readable khi co ket noi moi`,
  `// i-- để vòng sau kiểm tra lại vị trí i vì phần tử mới vừa chuyển vào`.
- Viết bằng tiếng Việt (có dấu hoặc không dấu), đặt cuối dòng hoặc ngay trên dòng đó.
- Thỉnh thoảng để lại code cũ đã comment (`// buffer[bytes_recv] = '\0';`). Nên xóa trước khi nộp BTL.

**Kiểm tra tham số đầu vào:** luôn làm ngay đầu `main`.

```c
if (argc != 2) {
    printf("Usage: %s <port>\n", argv[0]);   // hoặc fprintf(stderr, "usage: %s <ip> <port>\n", argv[0]);
    return 1;
}
```

**Xử lý lỗi:** có hai mức, và bạn thường làm đúng ở phần "dựng kết nối" nhưng bỏ qua ở vòng lặp.

- Mức đầy đủ (dùng cho `socket`, `bind`, `listen`, `connect`, `setsockopt`):

```c
if (bind(listener, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
    perror("bind");
    close(listener);
    exit(EXIT_FAILURE);
}
```

- Mức tối thiểu (hay gặp ở `send`, `listen`, `accept` trong bài select): không kiểm tra. Với BTL nên kiểm tra
  ít nhất `accept` và `send`.

---

## 3. Khung mẫu (chép rồi sửa)

> Chỉ dùng các hàm mạng có trong code mẫu của thầy (xem memory `teacher-toolkit-only`).
> Các khung dưới đây chỉ dùng `socket/bind/listen/accept/connect/send/recv/select/pthread`, đều nằm trong phạm vi đó.

### 3.1. Dựng server TCP (dùng chung cho mọi server)

```c
int main(int argc, char *argv[]) {
    if (argc != 2) {
        printf("Usage: %s <port>\n", argv[0]);
        return 1;
    }

    int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == -1) {
        perror("socket");
        exit(EXIT_FAILURE);
    }

    int opt = 1;
    if (setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) == -1) {
        perror("setsockopt");
        close(listener);
        exit(EXIT_FAILURE);
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(atoi(argv[1]));
    addr.sin_addr.s_addr = INADDR_ANY;
    if (bind(listener, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
        perror("bind");
        close(listener);
        exit(EXIT_FAILURE);
    }

    if (listen(listener, 64) == -1) {
        perror("listen");
        close(listener);
        exit(EXIT_FAILURE);
    }
    // ... vòng accept (3.2) hoặc vòng select (3.3)
}
```

Điểm đáng giữ: `memset(&addr, 0, ...)` (một số bài bạn quên), `SO_REUSEADDR`, `atoi(argv[1])`, backlog `64`.

### 3.2. Thread-per-client

```c
int clients[55];
int number_of_client = 0;
pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

void *handle_client(void *arg);

// trong main, sau listen:
while (1) {
    int client_socket = accept(listener, NULL, NULL);
    if (client_socket == -1) {
        perror("accept");
        continue;
    }
    int *arg = malloc(sizeof(int));          // mỗi luồng một bản sao fd, không truyền &client_socket
    *arg = client_socket;

    pthread_mutex_lock(&lock);
    add_client(client_socket);
    pthread_mutex_unlock(&lock);

    pthread_t thread;
    pthread_create(&thread, NULL, handle_client, arg);
    pthread_detach(thread);
}

void *handle_client(void *arg) {
    int client_socket = *(int*)arg;
    free(arg);
    char buffer[1024];
    while (1) {
        int bytes_recv = recv(client_socket, buffer, sizeof(buffer) - 1, 0);
        if (bytes_recv <= 0) {
            break;
        }
        buffer[bytes_recv] = '\0';
        send(client_socket, buffer, bytes_recv, 0);
    }

    pthread_mutex_lock(&lock);
    remove_client(client_socket);
    pthread_mutex_unlock(&lock);

    close(client_socket);
    return NULL;
}
```

Xóa client khỏi mảng bằng cách **đưa phần tử cuối vào chỗ trống** (cách bạn đã dùng):

```c
void remove_client(int client_socket) {
    for (int i = 0; i < number_of_client; i++) {
        if (clients[i] == client_socket) {
            clients[i] = clients[number_of_client - 1];
            number_of_client--;
            break;
        }
    }
}
```

### 3.3. Vòng lặp `select`

```c
fd_set read_fds;
int client_list[50] = {0};
int number_of_clients = 0;
int max_fd = listener;

while (1) {
    FD_ZERO(&read_fds);                       // dựng lại fd_set mỗi vòng
    FD_SET(listener, &read_fds);
    for (int i = 0; i < number_of_clients; i++) {
        FD_SET(client_list[i], &read_fds);
    }

    int active = select(max_fd + 1, &read_fds, NULL, NULL, NULL);
    if (active < 0) {
        break;
    }

    if (FD_ISSET(listener, &read_fds)) {
        int client = accept(listener, NULL, NULL);
        client_list[number_of_clients] = client;
        number_of_clients++;
        if (client > max_fd) max_fd = client;
    }

    for (int i = 0; i < number_of_clients; i++) {
        int client = client_list[i];
        if (FD_ISSET(client, &read_fds)) {
            char buffer[1024];
            int bytes_recv = recv(client, buffer, sizeof(buffer) - 1, 0);
            if (bytes_recv > 0) {
                send(client, buffer, bytes_recv, 0);
            }
            else {
                close(client);
                client_list[i] = client_list[number_of_clients - 1];
                number_of_clients--;
                i--;                          // kiểm tra lại vị trí i vì phần tử mới vừa chuyển vào
            }
        }
    }
}
```

Cần bổ sung khi làm BTL (bài luyện bạn chưa làm): chặn khi `number_of_clients` chạm giới hạn mảng.

### 3.4. Client TCP

```c
int main(int argc, char *argv[]) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s <ip> <port>\n", argv[0]);
        return 1;
    }
    int client_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (client_socket == -1) {
        perror("socket");
        exit(EXIT_FAILURE);
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(atoi(argv[2]));
    addr.sin_addr.s_addr = inet_addr(argv[1]);
    if (addr.sin_addr.s_addr == INADDR_NONE) {
        fprintf(stderr, "invalid ip: %s\n", argv[1]);
        close(client_socket);
        exit(EXIT_FAILURE);
    }

    if (connect(client_socket, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
        perror("connect");
        close(client_socket);
        exit(EXIT_FAILURE);
    }
    // ...
    close(client_socket);
    return 0;
}
```

### 3.5. Đọc từng dòng từ luồng TCP (kiểu bạn đã làm trong tcp-read-block)

Kỹ thuật: một buffer cố định + `buffered_len`, `recv` nối vào cuối, `strchr` tìm `'\n'`, `memmove` giữ phần dư.

```c
static bool process_line(int client_socket, char *line, int *mine) {
    char cmd[64] = "", a1[64] = "", a2[64] = "";
    int n = sscanf(line, "%63s %63s %63s", cmd, a1, a2);
    if (strcmp(cmd, "BUY") == 0) {
        if (n != 2) {
            send_str(client_socket, "400 BAD REQUEST\n");
            return true;
        }
        if (!is_valid_qty(a1)) return true;
        pthread_mutex_lock(&lock);
        bool can_buy = buy(atoi(a1));
        pthread_mutex_unlock(&lock);
        if (can_buy) {
            char mes[64] = "";
            sprintf(mes, "OK %d\n", stock);
            send_str(client_socket, mes);
            *mine = *mine + atoi(a1);
        }
        else send_str(client_socket, "SOULDOUT\n");
        pthread_mutex_unlock(&lock);
    }
    else if (strcmp(cmd, "MINE") == 0) {
        if (n != 1) {
            send_str(client_socket, "400 BAD REQUEST\n");
            return true;
        }
        char mes[64] = "";
        sprintf(mes, "MINE %d\n", *mine);
        send_str(client_socket, mes);
    }
    else if (strcmp(cmd, "LEFT") == 0) {
        if (n != 1) {
            send_str(client_socket, "400 BAD REQUEST\n");
            return true;
        }
        char mes[64] = "";
        sprintf(mes, "LEFT %d\n", stock);
        send_str(client_socket, mes);
    }
    else if (strcmp(cmd, "QUIT") == 0) {
        if (n != 1) {
            send_str(client_socket, "400 BAD REQUEST\n");
            return true;
        }
        send_str(client_socket, "BYE\n");
        return false;
    }
    else send_str(client_socket, "400 BAD REQUEST\n");
    return true;
}

void *handle_client_thread(void *arg) {
    int client_socket = *(int*)arg;
    free(arg);

    char buffer[BUF_SIZE];
    int buffered_len = 0;
    bool client_quit = false;
    bool skipping = false;
    int mine = 0;

    while (1) {
        int bytes_recv = recv(client_socket, buffer, sizeof(buffer) - buffered_len - 1, 0);
        if (bytes_recv <= 0) break;
        buffered_len += bytes_recv;
        buffer[buffered_len] = '\0';

        char *line_start = buffer;
        char *line_end;

        if (skipping) {
            char *nl = strchr(line_start, '\n');
            if (nl == NULL) {
                buffered_len = 0;
                continue;
            }
            line_start = nl + 1;
            skipping = false;
        }

        while (1) {
            line_end = strchr(line_start, '\n');
            if (line_end == NULL) break;
            *line_end = '\0';
            if (line_end > line_start && line_end[-1] == '\r') line_end[-1] = '\r';
            client_quit = !process_line(client_socket, line_start, &mine);
            line_start = line_end + 1;
        }

        if (client_quit) break;
        buffered_len -= (line_start - buffer);
        memmove(buffer, line_start, buffered_len);
        if (buffered_len >= BUF_SIZE - 1) {
            perror("Line too lone\n");
            skipping = true;
            buffered_len = 0;
        }
    }
    pthread_mutex_lock(&lock);
    number_of_client--;
    pthread_mutex_unlock(&lock);
    
    return NULL;
}
```

### 3.6. Đọc stdin theo dòng và phân tích (bài io-*)

```c
char line[512];
while (fgets(line, sizeof line, stdin)) {
    line[strcspn(line, "\r\n")] = '\0';                   // bỏ \r\n gọn một dòng
    char a[64] = "", b[64] = "", c[64] = "", extra[64] = "";
    int n = sscanf(line, "%63s %63s %63s %63s", a, b, c, extra);
    if (n != 3) {                                         // đọc 4 trường để bắt trường thừa
        printf("ERR\n");
        continue;
    }
    char *end;
    double value = strtod(c, &end);
    if (end == c || *end != '\0') {
        printf("ERR\n");
        continue;
    }
    // ...
}
```

---

## 4. Thói quen xử lý dữ liệu

- **Luôn dùng số byte thực nhận** khi gửi lại hoặc ghi ra: `send(fd, buffer, bytes_recv, 0)`,
  `fwrite(buffer, sizeof(char), bytes_recv, stdout)`. Không dùng `strlen(buffer)` cho dữ liệu từ socket.
- **`recv` chừa 1 byte** cho `'\0'`: `sizeof(buffer) - 1`.
- **`fflush(stdout)`** ngay sau `fwrite`/`printf` khi ghi dữ liệu nhận từ mạng.
- Dùng `read(STDIN_FILENO, ...)` thay vì `fgets` khi relay dữ liệu thô giữa stdin và socket.
- **`MSG_NOSIGNAL`** khi `send`/`recv` trong client đa luồng, để không chết vì SIGPIPE.
- Validate dữ liệu bằng các hàm nhỏ `is_valid_*` trả `bool`, rồi gộp trong một điều kiện:
  `if (!is_valid_id(id) || !is_valid_name(name) || !is_valid_grade(grade_num))`.
- Chuỗi con trong `snprintf`: có thói quen `snprintf(res, sizeof(res) - 1, ...)`. Dùng `sizeof(res)` là đủ.

---

## 5. Lỗi bạn đã mắc (đối chiếu từ lịch sử nộp bài)

Đây là phần quan trọng nhất khi debug. Xếp theo mức độ lặp lại.

### 5.1. Lỗi gõ sai (đã gây ra phần lớn các lần CE)

| Gõ sai | Đúng |
|---|---|
| `AF_NET` | `AF_INET` |
| `IPPROTOCO_TCP` | `IPPROTO_TCP` |
| `sizef(addr)` | `sizeof(addr)` |
| `struct sockadd_in` | `struct sockaddr_in` |
| `thread_t thread` | `pthread_t thread` |
| `(sockaddr*)&addr` thiếu `struct` | `(struct sockaddr*)&addr` |

→ Dùng `gcc -Wall -Wextra` trước khi nộp. Nếu đã sửa đúng một lỗi thì tìm lại cả các lỗi cùng loại.

### 5.2. Sai kiểu hoặc sai đối số

- `htons(argv[1])` quên `atoi`. Đúng: `htons(atoi(argv[1]))`.
- `setsockopt(SO_REUSEADDR);` thiếu đủ 5 đối số. Mẫu đúng ở mục 3.1.
- `while (ssize_t n = recv(...) > 0)` là thói quen C++ và sai thứ tự ưu tiên. Viết
  `int n = recv(...); if (n <= 0) break;`.
- `close(EXIT_FAILURE)` trong thread-client (vẫn được AC nhưng sai). Đúng: `exit(EXIT_FAILURE)`.

### 5.3. Lỗi logic hay lặp lại

- **Không bật `SO_REUSEADDR`** → server khởi động lại bị "Address already in use" (các lần NL ở tcp-echo, select-two-ports).
- **Backlog `listen` quá nhỏ** (5) với nhiều client kết nối cùng lúc → nâng lên 64.
- **Truyền `&client_socket` cho luồng** thay vì `malloc` một `int` riêng → hai luồng đọc nhầm fd của nhau.
- **Biến đếm khai báo lại trong `main`** (`int number_of_client = 0;`) che biến toàn cục → các hàm khác thấy giá trị cũ.
- **Dùng `strlen(buffer)` thay cho `bytes_recv`**, và dùng `fgets` ở chỗ cần `read` → mất byte `\0` hoặc cắt nội dung.
- **Quên `fflush(stdout)`** khi in dữ liệu nhận được.
- **`recv` vào đầu buffer thay vì `buffer + buffered_len`** khi đang ghép dòng.
- **So sánh quá lỏng** (`strncmp(line, "END", 3)` khớp cả `ENDX`). Cần thêm kiểm tra độ dài hoặc `strcmp`.
- **`sscanf` không kiểm tra giá trị trả về**, `strtod` không kiểm tra `end`. Mỗi lệnh này phải đi kèm một điều kiện kiểm tra ngay sau đó.
- **Gọi `strchr` rồi dereference mà không kiểm tra NULL** (`*end = '\0'` khi dòng không có `\n`). Dùng `strcspn(line, "\r\n")`.
- Với `strtod`: phải xét cả `errno == ERANGE` kèm `isinf(...)`, không chỉ `ERANGE`.

### 5.4. Thói quen đáng chỉnh khi làm BTL

- Bỏ trống kiểm tra lỗi ở `accept`/`send`/`listen` trong bài select.
- Không `memset(&addr, 0, sizeof(addr))` ở vài bài (struct còn rác ở `sin_zero`).
- Còn để sót code cũ đã comment và comment tên bài (`// TODO ...`).
- Hai kiểu `int* arg` và `int *arg` lẫn trong cùng file.
- Chưa có bài nào dùng cấu trúc `struct` cho client (ví dụ `struct client { int fd; char name[32]; }`).
  Với BTL có nhiều trạng thái cho mỗi client (đăng nhập, đặt vé...), nên làm mảng `struct` thay vì nhiều mảng song song.

---

## 6. Checklist trước khi nộp / khi debug

1. `gcc -Wall -Wextra -o app app.c` không còn warning.
2. Tìm lại các lỗi gõ ở mục 5.1.
3. Mọi `send`/`fwrite` dùng số byte thực.
4. Mọi `recv <= 0` đều dẫn đến `close` + xóa khỏi danh sách client.
5. `SO_REUSEADDR` đã bật, `atoi` đã có.
6. Truyền dữ liệu cho luồng bằng bản sao cấp phát riêng, `free` trong luồng.
7. Dữ liệu nhập luôn được kiểm tra: giá trị trả về của `sscanf`, `end` của `strtod`.
8. Xóa code comment dư và `// TODO` mẫu.
9. Đọc lại theo mục 7: có chỗ nào "vẽ vời" hơn mức code mẫu của thầy không.

---

## 7. Giữ code đơn giản (không "vẽ vời")

Thước đo: **người chỉ mới đọc code mẫu trong `IT4062/` vẫn đọc hiểu được**. Code mẫu của thầy viết thẳng ký tự,
dùng hàm thư viện chuẩn, không có lớp bọc thừa. Code BTL được chặt chẽ hơn (kiểm tra lỗi, chặn tràn buffer
theo c-conventions.md), nhưng không được rắc rối hơn mức cần.

| # | Quy tắc | Không nên | Nên |
|---|---|---|---|
| G1 | Ký tự của giao thức viết thẳng. Chỉ `#define` cho kích thước và giới hạn (đặt trong `size_limits.h`) | `#define FIELD_SEPARATOR '\|'` | `strchr(field, '\|')` |
| G2 | Chỉ tách hàm phụ khi nó được gọi từ 2 chỗ trở lên, hoặc làm hàm chính dễ đọc hơn rõ rệt. Không tạo hàm phụ chỉ để trả thêm một giá trị | `escape_into(..., &length)` cộng `codec_escape` bọc nó | Gọi `codec_escape` rồi `length += strlen(out + length)` |
| G3 | Một tình huống, một mã lỗi. Không chọn mã lỗi theo hoàn cảnh nếu người gọi xử lý như nhau | Cờ `limited_by_protocol` để chọn `TRUNCATED` hay `LINE_TOO_LONG` | Không vừa là `STATUS_LINE_TOO_LONG` |
| G4 | Có hàm thư viện chuẩn thì dùng, không tự viết bảng tra hay tự chuyển đổi | Bảng `"0123456789ABCDEF"`, hàm `hex_digit_value` tự viết | `snprintf(out, 4, "%%%02X", c)`, `isxdigit`, `strtol(hex, NULL, 16)` |
| G5 | Không dùng mẹo hay toán tử ba ngôi để né trường hợp biên; viết `if` rõ ràng, comment vì sao | `int low = (high < 0) ? -1 : ...` | `if (!isxdigit(s[1]) \|\| !isxdigit(s[2])) return ...;` (`\|\|` tự dừng khi gặp `'\0'`) |
| G6 | Chỉ kiểm tra dữ liệu từ bên ngoài (mạng, người dùng, file) và những gì đặc tả đòi. Không kiểm tra lại tham số mà code của chính mình truyền vào | Chặn `field_count > MAX_FIELD_COUNT` trong `codec_join` | Bỏ; người gọi là code của mình |
| G7 | Không đặt tên biến trùng hàm hệ thống | `read`, `write`, `send`, `close`, `index` | `src`, `dst`, `bytes_send` |
| G8 | Định dạng theo mục 1 cả trong code BTL | `} else {`, `if (p) *p = '\0';` | `}` rồi `else {` dòng sau; phép gán trong `if` luôn có `{}` |

Những chỗ **trông dài nhưng phải giữ** vì đặc tả hoặc vì an toàn: kiểm tra chỗ trống trước mỗi lần ghi vào
buffer, kiểm tra giá trị trả về của hàm có thể lỗi, và các quy tắc trong `protocol.md` (ví dụ giải mã `%XX`
đầy đủ chứ không chỉ `%20` như `http_server.c` của thầy).
