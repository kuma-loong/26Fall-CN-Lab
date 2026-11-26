#include "driver.h"
#include "net.h"
#include "tcp.h"

#define HTTP_MAX_PATH_LENGTH 1024
#define HTTP_MAX_RESPONSE_LENGTH 1024
#define HTTP_LISTEN_PORT 80

/**
 * @brief 根据文件路径返回对应的 MIME 类型
 *
 * @param file_path 文件路径
 * @return MIME 类型字符串
 *         -  "text/html; charset=utf-8" ：HTML 文件（.html 或 .htm）
 *         -  "text/css"                 ：CSS 样式表（.css）
 *         -  "image/jpeg"               ：JPEG 图片（.jpg 或 .jpeg）
 *         -  "application/octet-stream" ：默认值，表示未知或二进制数据
 */
static inline const char *http_get_mime_type(const char *file_path) {
    const char *extension = strrchr(file_path, '.');
    if (extension) {
        if (!strcmp(extension, ".html") || !strcmp(extension, ".htm"))
            return "text/html; charset=utf-8";
        if (!strcmp(extension, ".css"))
            return "text/css";
        if (!strcmp(extension, ".jpg") || !strcmp(extension, ".jpeg"))
            return "image/jpeg";
    }
    return "application/octet-stream";  // 默认类型
}

/**
 * @brief 响应函数
 *
 * @param tcp_conn  指向当前 TCP 连接的指针
 * @param url_path  资源文件路径
 * @param port      本连接端口
 * @param dst_ip    目标 IP 地址
 * @param dst_port  目标端口
 */
void http_respond(tcp_conn_t *tcp_conn, char *url_path, uint16_t port, uint8_t *dst_ip, uint16_t dst_port) {
    static const char not_found_body[] =
        "<!doctype html><html><title>Not Found</title>"
        "<body>The requested resource was not found.</body></html>";
    if (!strcmp(url_path, "/"))
        url_path = "/index.html";

    char file_path[HTTP_MAX_PATH_LENGTH];
    int path_len = snprintf(file_path, sizeof(file_path), "%s%s", HTTP_RESOURCE_DIR, url_path);
    // 静态资源路径可能在 Windows 上使用反斜杠进入上级目录。
    FILE *file = NULL;
    if (url_path[0] == '/' && !strstr(url_path, "..") &&
        !strchr(url_path, '\\') && !strchr(url_path, ':') &&
        path_len >= 0 && (size_t)path_len < sizeof(file_path))
        file = fopen(file_path, "rb");

    long file_size = -1;
    if (file) {
        if (fseek(file, 0, SEEK_END) == 0)
            file_size = ftell(file);
        if (file_size < 0 || fseek(file, 0, SEEK_SET) != 0) {
            fclose(file);
            file = NULL;
        }
    }

    char response[HTTP_MAX_RESPONSE_LENGTH];
    size_t content_length = file ? (size_t)file_size : sizeof(not_found_body) - 1;
    int header_len = snprintf(response, sizeof(response),
                              "HTTP/1.1 %s\r\n"
                              "Connection: Keep-Alive\r\n"
                              "Content-Type: %s\r\n"
                              "Content-Length: %zu\r\n\r\n",
                              file ? "200 OK" : "404 Not Found",
                              file ? http_get_mime_type(file_path) : "text/html; charset=utf-8",
                              content_length);
    tcp_send(tcp_conn, (uint8_t *)response, header_len, port, dst_ip, dst_port);

    if (!file) {
        tcp_send(tcp_conn, (uint8_t *)not_found_body, content_length, port, dst_ip, dst_port);
        return;
    }

    size_t bytes_read;
    while ((bytes_read = fread(response, 1, sizeof(response), file)) > 0)
        tcp_send(tcp_conn, (uint8_t *)response, bytes_read, port, dst_ip, dst_port);
    fclose(file);
}

void http_request_handler(tcp_conn_t *tcp_conn, uint8_t *data, size_t len, uint8_t *src_ip, uint16_t src_port) {
    const size_t method_len = sizeof("GET ") - 1;
    if (len <= method_len || memcmp(data, "GET ", method_len) != 0)
        return;

    const uint8_t *path_start = data + method_len;
    const uint8_t *path_end = memchr(path_start, ' ', len - method_len);
    if (!path_end || path_end == path_start)
        return;

    size_t path_len = path_end - path_start;
    char url_path[HTTP_MAX_PATH_LENGTH];
    if (path_len >= sizeof(url_path) || memchr(path_start, '\0', path_len))
        return;
    memcpy(url_path, path_start, path_len);
    url_path[path_len] = '\0';
    http_respond(tcp_conn, url_path, HTTP_LISTEN_PORT, src_ip, src_port);
}

int main(int argc, char const *argv[]) {
    if (net_init() == -1) {  // 初始化协议栈
        printf("net init failed.");
        return -1;
    }

    tcp_open(HTTP_LISTEN_PORT, http_request_handler);  // 注册端口的tcp监听回调

    while (1) {
        net_poll();  // 一次主循环
    }

    return 0;
}
