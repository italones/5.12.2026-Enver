#include "common.hpp"
#include <iostream>
#include <vector>
#include <thread>
#include <mutex>
#include <map>
#include <random>
#include <chrono>
#include <cstring>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>

using Clock = std::chrono::steady_clock;

// ---------- Вспомогательные функции ----------
static const char* moveName(Move m) {
    switch (m) {
        case Move::ROCK: return "Камень";
        case Move::PAPER: return "Бумага";
        case Move::SCISSORS: return "Ножницы";
        case Move::LIZARD: return "Ящерица";
        case Move::SPOCK: return "Спок";
        case Move::SURRENDER: return "Сдался";
        case Move::DRAW_OFFER: return "Предложил ничью";
    }
    return "?";
}

// Кто побеждает: возвращает 0 — ничья, 1 — победил p1, 2 — победил p2
static int resolveRound(Move a, Move b) {
    if (a == b) return 0;
    // Таблица побед: ключ — победившая фигура, значение — что она бьёт
    auto beats = [](Move x, Move y) {
        switch (x) {
            case Move::ROCK:     return y == Move::SCISSORS || y == Move::LIZARD;
            case Move::PAPER:    return y == Move::ROCK     || y == Move::SPOCK;
            case Move::SCISSORS: return y == Move::PAPER    || y == Move::LIZARD;
            case Move::LIZARD:   return y == Move::PAPER    || y == Move::SPOCK;
            case Move::SPOCK:    return y == Move::ROCK     || y == Move::SCISSORS;
            default: return false;
        }
    };
    if (beats(a, b)) return 1;
    if (beats(b, a)) return 2;
    return 0;
}

static Move randomMove(std::mt19937& rng) {
    std::uniform_int_distribution<int> d(0, 4);
    return static_cast<Move>(d(rng));
}

// ---------- Статистика ----------
struct GameStats {
    std::vector<std::pair<Move, Move>> rounds; // ходы в раундах
    int winner = 0;           // 0 ничья, 1 p1, 2 p2
    int scoreP1 = 0, scoreP2 = 0;
    long durationSec = 0;
    std::map<Move, int> moveFreq;
};

struct MatchStats {
    std::vector<GameStats> games;
    int winner = 0;           // 0 ничья, 1 p1, 2 p2
};

// ---------- Игровая сессия (один матч) ----------
class Session {
public:
    Session(int fd1, int fd2, Mode mode, int gamesInMatch, int roundsInGame,
            std::mt19937& rng)
        : fd_{fd1, fd2}, mode_(mode), gamesInMatch_(gamesInMatch),
          roundsInGame_(roundsInGame), rng_(rng) {}

    void run() {
        // Приветствие обоим клиентам
        sendWelcome(0);
        sendWelcome(1);

        MatchStats match;

        for (int g = 0; g < gamesInMatch_; ++g) {
            GameStats gs;
            auto t0 = Clock::now();
            int score[2] = {0, 0};

            // Сообщаем клиентам: начинается игра g+1
            for (int p = 0; p < 2; ++p) {
                sendType(fd_[p], MsgType::INFO);
                sendString(fd_[p], "=== Игра " + std::to_string(g + 1) +
                                   " из " + std::to_string(gamesInMatch_) + " ===");
            }

            bool gameAborted = false;
            int abortedWinner = 0; // кто выиграл при досрочном завершении

            for (int r = 0; r < roundsInGame_; ++r) {
                // Запрашиваем ходы
                Move m[2];
                bool surrendered[2] = {false, false};
                bool drawOffered[2] = {false, false};
                bool roundAborted = false;

                for (int p = 0; p < 2; ++p) {
                    Move mv;
                    if (!requestMove(p, r, score[0], score[1], mv)) {
                        // клиент отключился
                        gameAborted = true;
                        abortedWinner = (p == 0) ? 2 : 1;
                        break;
                    }
                    if (mv == Move::SURRENDER) {
                        surrendered[p] = true; roundAborted = true; m[p] = mv;
                        m[1 - p] = Move::ROCK; // заглушка, не используется
                        break;
                    }
                    if (mv == Move::DRAW_OFFER) {
                        drawOffered[p] = true; roundAborted = true;
                        m[p] = mv; m[1 - p] = Move::ROCK;
                        break;
                    }
                    m[p] = mv;
                }
                if (gameAborted) break;

                if (roundAborted) {
                    // Досрочное завершение игры
                    int winner = 0;
                    std::string reason;
                    if (surrendered[0]) { winner = 2; reason = "Игрок 1 признал поражение"; }
                    else if (surrendered[1]) { winner = 1; reason = "Игрок 2 признал поражение"; }
                    else if (drawOffered[0] || drawOffered[1]) {
                        // ничья принимается автоматически для простоты
                        winner = 0; reason = "Предложена ничья — игра завершена вничью";
                    }
                    gs.winner = winner;
                    gs.scoreP1 = score[0];
                    gs.scoreP2 = score[1];
                    gs.durationSec = std::chrono::duration_cast<std::chrono::seconds>(
                                         Clock::now() - t0).count();
                    match.games.push_back(gs);

                    for (int p = 0; p < 2; ++p) {
                        sendType(fd_[p], MsgType::INFO);
                        sendString(fd_[p], reason);
                    }
                    sendGameResult(gs, g);
                    gameAborted = true;
                    break;
                }

                // Определяем результат раунда
                int w = resolveRound(m[0], m[1]);
                if (w == 1) score[0]++;
                else if (w == 2) score[1]++;

                gs.rounds.emplace_back(m[0], m[1]);
                gs.moveFreq[m[0]]++;
                gs.moveFreq[m[1]]++;

                for (int p = 0; p < 2; ++p) {
                    uint8_t t = static_cast<uint8_t>(MsgType::ROUND_RESULT);
                    uint8_t a = static_cast<uint8_t>(m[0]);
                    uint8_t b = static_cast<uint8_t>(m[1]);
                    uint8_t win = static_cast<uint8_t>(w);
                    sendAll(fd_[p], &t, 1);
                    sendAll(fd_[p], &a, 1);
                    sendAll(fd_[p], &b, 1);
                    sendAll(fd_[p], &win, 1);
                }
            }

            if (gameAborted) {
                // уже добавлено в match.games
            } else {
                gs.winner = (score[0] > score[1]) ? 1 : (score[1] > score[0] ? 2 : 0);
                gs.scoreP1 = score[0];
                gs.scoreP2 = score[1];
                gs.durationSec = std::chrono::duration_cast<std::chrono::seconds>(
                                     Clock::now() - t0).count();
                match.games.push_back(gs);
                sendGameResult(gs, g);
            }
        }

        // Итог матча
        int w1 = 0, w2 = 0;
        for (auto& g : match.games) {
            if (g.winner == 1) w1++;
            else if (g.winner == 2) w2++;
        }
        match.winner = (w1 > w2) ? 1 : (w2 > w1 ? 2 : 0);

        // Статистика матча
        std::map<Move, int> totalFreq;
        for (auto& g : match.games)
            for (auto& kv : g.moveFreq) totalFreq[kv.first] += kv.second;

        Move mostPopular = Move::ROCK, leastPopular = Move::ROCK;
        int maxC = -1, minC = INT32_MAX;
        for (auto& kv : totalFreq) {
            if (kv.second > maxC) { maxC = kv.second; mostPopular = kv.first; }
            if (kv.second < minC) { minC = kv.second; leastPopular = kv.first; }
        }

        std::string report;
        report += "=== ИТОГИ МАТЧА ===\n";
        for (size_t i = 0; i < match.games.size(); ++i) {
            auto& g = match.games[i];
            report += "Игра " + std::to_string(i + 1) + ": ";
            if (g.winner == 0) report += "ничья";
            else report += "победил игрок " + std::to_string(g.winner);
            report += " (" + std::to_string(g.scoreP1) + ":" + std::to_string(g.scoreP2) +
                      ", " + std::to_string(g.durationSec) + " c)\n";
        }
        report += "Результат матча: ";
        if (match.winner == 0) report += "ничья\n";
        else report += "победил игрок " + std::to_string(match.winner) + "\n";
        report += "Самая популярная фигура: " + std::string(moveName(mostPopular)) +
                  " (" + std::to_string(maxC) + " раз)\n";
        report += "Самая непопулярная фигура: " + std::string(moveName(leastPopular)) +
                  " (" + std::to_string(minC) + " раз)\n";
        report += "Режим: " + modeName() + "\n";

        for (int p = 0; p < 2; ++p) {
            sendType(fd_[p], MsgType::MATCH_RESULT);
            sendString(fd_[p], report);
            sendType(fd_[p], MsgType::GAME_OVER);
        }

        ::close(fd_[0]);
        ::close(fd_[1]);
    }

private:
    std::string modeName() const {
        switch (mode_) {
            case Mode::HUMAN_VS_HUMAN: return "Человек-Человек";
            case Mode::HUMAN_VS_COMPUTER: return "Человек-Компьютер";
            case Mode::COMPUTER_VS_COMPUTER: return "Компьютер-Компьютер";
        }
        return "?";
    }

    void sendWelcome(int p) {
        uint8_t t = static_cast<uint8_t>(MsgType::WELCOME);
        uint8_t mode = static_cast<uint8_t>(mode_);
        uint16_t rounds = htons(static_cast<uint16_t>(roundsInGame_));
        uint16_t games = htons(static_cast<uint16_t>(gamesInMatch_));
        sendAll(fd_[p], &t, 1);
        sendAll(fd_[p], &mode, 1);
        sendAll(fd_[p], &rounds, 2);
        sendAll(fd_[p], &games, 2);
    }

    // Запрос хода у игрока p. Возвращает false при отключении.
    bool requestMove(int p, int round, int s1, int s2, Move& out) {
        // Если этот игрок — компьютер, ход генерируется на сервере
        bool isComputer = (mode_ == Mode::COMPUTER_VS_COMPUTER) ||
                          (mode_ == Mode::HUMAN_VS_COMPUTER && p == 1);
        if (isComputer) {
            out = randomMove(rng_);
            // всё равно уведомим клиента, что «компьютер сделал ход» (для отображения)
            uint8_t t = static_cast<uint8_t>(MsgType::ASK_MOVE);
            uint8_t pid = static_cast<uint8_t>(p);
            uint8_t r = static_cast<uint8_t>(round);
            uint16_t a = htons(static_cast<uint16_t>(s1));
            uint16_t b = htons(static_cast<uint16_t>(s2));
            sendAll(fd_[p], &t, 1);
            sendAll(fd_[p], &pid, 1);
            sendAll(fd_[p], &r, 1);
            sendAll(fd_[p], &a, 2);
            sendAll(fd_[p], &b, 2);
            // компьютер «отвечает» сразу — но клиенту не нужно ничего слать
            return true;
        }

        // Человек: отправляем ASK_MOVE и ждём ответ
        uint8_t t = static_cast<uint8_t>(MsgType::ASK_MOVE);
        uint8_t pid = static_cast<uint8_t>(p);
        uint8_t r = static_cast<uint8_t>(round);
        uint16_t a = htons(static_cast<uint16_t>(s1));
        uint16_t b = htons(static_cast<uint16_t>(s2));
        if (!sendAll(fd_[p], &t, 1)) return false;
        if (!sendAll(fd_[p], &pid, 1)) return false;
        if (!sendAll(fd_[p], &r, 1)) return false;
        if (!sendAll(fd_[p], &a, 2)) return false;
        if (!sendAll(fd_[p], &b, 2)) return false;

        uint8_t mt;
        if (!recvAll(fd_[p], &mt, 1)) return false;
        if (mt == static_cast<uint8_t>(MsgType::MOVE)) {
            uint8_t mv;
            if (!recvAll(fd_[p], &mv, 1)) return false;
            out = static_cast<Move>(mv);
            return true;
        }
        if (mt == static_cast<uint8_t>(MsgType::SURRENDER)) {
            out = Move::SURRENDER;
            return true;
        }
        if (mt == static_cast<uint8_t>(MsgType::DRAW_REQUEST)) {
            out = Move::DRAW_OFFER;
            return true;
        }
        return false;
    }

    void sendGameResult(const GameStats& gs, int gameIndex) {
        for (int p = 0; p < 2; ++p) {
            uint8_t t = static_cast<uint8_t>(MsgType::GAME_RESULT);
            uint8_t w = static_cast<uint8_t>(gs.winner);
            uint32_t dur = htonl(static_cast<uint32_t>(gs.durationSec));
            uint16_t s1 = htons(static_cast<uint16_t>(gs.scoreP1));
            uint16_t s2 = htons(static_cast<uint16_t>(gs.scoreP2));
            sendAll(fd_[p], &t, 1);
            sendAll(fd_[p], &w, 1);
            sendAll(fd_[p], &dur, 4);
            sendAll(fd_[p], &s1, 2);
            sendAll(fd_[p], &s2, 2);

            // Подробная статистика игры строкой
            std::string s = "Статистика игры " + std::to_string(gameIndex + 1) + ":\n";
            for (size_t i = 0; i < gs.rounds.size(); ++i) {
                s += "  Раунд " + std::to_string(i + 1) + ": " +
                     moveName(gs.rounds[i].first) + " vs " +
                     moveName(gs.rounds[i].second) + "\n";
            }
            s += "  Счёт: " + std::to_string(gs.scoreP1) + ":" + std::to_string(gs.scoreP2) +
                 ", длительность: " + std::to_string(gs.durationSec) + " c\n";
            sendString(fd_[p], s);
        }
    }

    int fd_[2];
    Mode mode_;
    int gamesInMatch_;
    int roundsInGame_;
    std::mt19937& rng_;
};

// ---------- main ----------
int main(int argc, char** argv) {
    int port = (argc > 1) ? std::stoi(argv[1]) : 5555;

    int srv = ::socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) { perror("socket"); return 1; }
    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(static_cast<uint16_t>(port));

    if (::bind(srv, (sockaddr*)&addr, sizeof(addr)) < 0) { perror("bind"); return 1; }
    if (::listen(srv, 8) < 0) { perror("listen"); return 1; }

    std::cout << "Сервер запущен на порту " << port << "\n";
    std::mt19937 rng(std::random_device{}());

    while (true) {
        // Принимаем двух клиентов (для всех режимов — два сокета;
        // в режиме «человек-компьютер» второй сокет всё равно нужен как канал
        // отображения для «компьютера», но ходы генерирует сервер)
        int fd1 = ::accept(srv, nullptr, nullptr);
        if (fd1 < 0) { perror("accept"); continue; }
        std::cout << "Клиент 1 подключён\n";

        int fd2 = ::accept(srv, nullptr, nullptr);
        if (fd2 < 0) { ::close(fd1); continue; }
        std::cout << "Клиент 2 подключён\n";

        // Читаем от первого клиента запрошенный режим (1 байт)
        uint8_t modeByte;
        if (!recvAll(fd1, &modeByte, 1)) { ::close(fd1); ::close(fd2); continue; }
        Mode mode = static_cast<Mode>(modeByte);

        // Параметры матча: игры и раунды (по умолчанию 3 игры по 5 раундов)
        int gamesInMatch = 3, roundsInGame = 5;

        // Запускаем сессию в отдельном потоке
        std::thread([fd1, fd2, mode, gamesInMatch, roundsInGame, &rng]() mutable {
            std::mt19937 localRng(std::random_device{}());
            Session s(fd1, fd2, mode, gamesInMatch, roundsInGame, localRng);
            s.run();
        }).detach();
    }
    return 0;
}