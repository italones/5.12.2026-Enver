#pragma once
#include <string>
#include <cstdint>
#include <arpa/inet.h>

// ---------- Фигуры ----------
enum class Move : uint8_t {
    ROCK = 0, PAPER, SCISSORS, LIZARD, SPOCK,
    SURRENDER = 100,   // признать поражение
    DRAW_OFFER = 101   // предложить ничью
};

// ---------- Режимы игры ----------
enum class Mode : uint8_t {
    HUMAN_VS_HUMAN = 0,
    HUMAN_VS_COMPUTER,
    COMPUTER_VS_COMPUTER
};

// ---------- Типы сообщений протокола ----------
enum class MsgType : uint8_t {
    // server -> client
    WELCOME = 1,        // uint8 mode, uint16 rounds_in_game, uint16 games_in_match
    ASK_MOVE,           // uint8 player_id, uint8 round, uint16 score_p1, uint16 score_p2
    ROUND_RESULT,       // uint8 p1move, uint8 p2move, uint8 winner(0=draw,1=p1,2=p2)
    GAME_RESULT,        // uint8 winner, uint32 duration_sec, uint16 score_p1, uint16 score_p2
    MATCH_RESULT,       // uint8 winner, статистика строками
    STATS_TEXT,         // строка статистики (UTF-8, с завершающим '\0')
    INFO,               // произвольная текстовая информация
    GAME_OVER,          // конец матча
    ERROR_MSG,

    // client -> server
    MOVE = 50,          // uint8 move
    DRAW_REQUEST,       // игрок предлагает ничью
    SURRENDER,          // игрок сдаётся
    READY               // клиент готов начать
};

// ---------- Утилиты сериализации ----------
inline bool sendAll(int fd, const void* buf, size_t len) {
    const char* p = static_cast<const char*>(buf);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = ::send(fd, p + sent, len - sent, 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

inline bool recvAll(int fd, void* buf, size_t len) {
    char* p = static_cast<char*>(buf);
    size_t got = 0;
    while (got < len) {
        ssize_t n = ::recv(fd, p + got, len - got, 0);
        if (n <= 0) return false;
        got += static_cast<size_t>(n);
    }
    return true;
}

// Отправка простого сообщения типа MsgType без полезной нагрузки
inline bool sendType(int fd, MsgType t) {
    uint8_t b = static_cast<uint8_t>(t);
    return sendAll(fd, &b, 1);
}

// Отправка строки: [uint32 len][bytes]
inline bool sendString(int fd, const std::string& s) {
    uint32_t len = htonl(static_cast<uint32_t>(s.size()));
    if (!sendAll(fd, &len, 4)) return false;
    if (!s.empty() && !sendAll(fd, s.data(), s.size())) return false;
    return true;
}

inline bool recvString(int fd, std::string& out) {
    uint32_t len = 0;
    if (!recvAll(fd, &len, 4)) return false;
    len = ntohl(len);
    if (len > 1u << 20) return false; // защита от мусора
    out.resize(len);
    if (len && !recvAll(fd, out.data(), len)) return false;
    return true;
}