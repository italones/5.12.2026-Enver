#include "common.hpp"
#include <iostream>
#include <string>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static const char* moveName(uint8_t m) {
    switch (static_cast<Move>(m)) {
        case Move::ROCK: return "Камень";
        case Move::PAPER: return "Бумага";
        case Move::SCISSORS: return "Ножницы";
        case Move::LIZARD: return "Ящерица";
        case Move::SPOCK: return "Спок";
        default: return "?";
    }
}

static int readInt(const std::string& prompt, int lo, int hi) {
    while (true) {
        std::cout << prompt;
        std::string s;
        if (!std::getline(std::cin, s)) return lo;
        try {
            int v = std::stoi(s);
            if (v >= lo && v <= hi) return v;
        } catch (...) {}
        std::cout << "Введите число от " << lo << " до " << hi << "\n";
    }
}

int main(int argc, char** argv) {
    std::string host = (argc > 1) ? argv[1] : "127.0.0.1";
    int port = (argc > 2) ? std::stoi(argv[2]) : 5555;

    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { perror("socket"); return 1; }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) <= 0) {
        std::cerr << "Неверный адрес\n"; return 1;
    }
    if (::connect(fd, (sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("connect"); return 1;
    }

    // Выбор режима (отправляет только первый клиент; второй шлёт то же самое,
    // сервер читает режим только у первого)
    std::cout << "Выберите режим игры:\n"
              << "  1 — Человек-Человек\n"
              << "  2 — Человек-Компьютер\n"
              << "  3 — Компьютер-Компьютер\n";
    int modeChoice = readInt("Ваш выбор: ", 1, 3);
    uint8_t modeByte = static_cast<uint8_t>(modeChoice - 1);
    sendAll(fd, &modeByte, 1);

    std::string modeName;
    switch (modeChoice) {
        case 1: modeName = "Человек-Человек"; break;
        case 2: modeName = "Человек-Компьютер"; break;
        case 3: modeName = "Компьютер-Компьютер"; break;
    }

    bool myTurn = false;

    while (true) {
        uint8_t t;
        if (!recvAll(fd, &t, 1)) break;

        switch (static_cast<MsgType>(t)) {
            case MsgType::WELCOME: {
                uint8_t mode; uint16_t rounds, games;
                if (!recvAll(fd, &mode, 1)) return 0;
                if (!recvAll(fd, &rounds, 2)) return 0;
                if (!recvAll(fd, &games, 2)) return 0;
                rounds = ntohs(rounds); games = ntohs(games);
                std::cout << "\n=== Добро пожаловать! ===\n"
                          << "Режим: " << modeName << "\n"
                          << "Матч: " << games << " игр по " << rounds << " раундов\n";
                break;
            }
            case MsgType::INFO: {
                std::string s;
                if (!recvString(fd, s)) return 0;
                std::cout << s << "\n";
                break;
            }
            case MsgType::ASK_MOVE: {
                uint8_t pid, round;
                uint16_t s1, s2;
                if (!recvAll(fd, &pid, 1)) return 0;
                if (!recvAll(fd, &round, 1)) return 0;
                if (!recvAll(fd, &s1, 2)) return 0;
                if (!recvAll(fd, &s2, 2)) return 0;
                s1 = ntohs(s1); s2 = ntohs(s2);

                std::cout << "\n--- Раунд " << (int)round + 1 << " ---\n"
                          << "Счёт: " << s1 << " : " << s2 << "\n";

                bool isComputer = (modeChoice == 3) || (modeChoice == 2 && pid == 1);
                if (isComputer) {
                    std::cout << "(ход компьютера...)\n";
                    break; // сервер сам сгенерирует ход
                }

                std::cout << "Ваш ход:\n"
                          << "  1 — Камень\n  2 — Бумага\n  3 — Ножницы\n"
                          << "  4 — Ящерица\n  5 — Спок\n"
                          << "  6 — Предложить ничью\n  7 — Признать поражение\n";
                int c = readInt("Выбор: ", 1, 7);
                if (c == 6) {
                    sendType(fd, MsgType::DRAW_REQUEST);
                } else if (c == 7) {
                    sendType(fd, MsgType::SURRENDER);
                } else {
                    uint8_t mt = static_cast<uint8_t>(MsgType::MOVE);
                    uint8_t mv = static_cast<uint8_t>(c - 1);
                    sendAll(fd, &mt, 1);
                    sendAll(fd, &mv, 1);
                }
                break;
            }
            case MsgType::ROUND_RESULT: {
                uint8_t a, b, w;
                if (!recvAll(fd, &a, 1)) return 0;
                if (!recvAll(fd, &b, 1)) return 0;
                if (!recvAll(fd, &w, 1)) return 0;
                std::cout << "Игрок 1: " << moveName(a)
                          << " | Игрок 2: " << moveName(b) << " -> ";
                if (w == 0) std::cout << "ничья\n";
                else std::cout << "победил игрок " << (int)w << "\n";
                break;
            }
            case MsgType::GAME_RESULT: {
                uint8_t w; uint32_t dur; uint16_t s1, s2;
                if (!recvAll(fd, &w, 1)) return 0;
                if (!recvAll(fd, &dur, 4)) return 0;
                if (!recvAll(fd, &s1, 2)) return 0;
                if (!recvAll(fd, &s2, 2)) return 0;
                dur = ntohl(dur); s1 = ntohs(s1); s2 = ntohs(s2);
                std::cout << "\n*** Игра завершена: ";
                if (w == 0) std::cout << "ничья";
                else std::cout << "победил игрок " << (int)w;
                std::cout << " (счёт " << s1 << ":" << s2
                          << ", " << dur << " c) ***\n";
                std::string stats;
                if (!recvString(fd, stats)) return 0;
                std::cout << stats;
                break;
            }
            case MsgType::MATCH_RESULT: {
                std::string s;
                if (!recvString(fd, s)) return 0;
                std::cout << "\n" << s;
                break;
            }
            case MsgType::GAME_OVER: {
                std::cout << "\nМатч окончен. Отключение.\n";
                ::close(fd);
                return 0;
            }
            case MsgType::ERROR_MSG: {
                std::string s;
                if (recvString(fd, s)) std::cerr << "Ошибка: " << s << "\n";
                break;
            }
            default:
                break;
        }
    }

    ::close(fd);
    return 0;
}