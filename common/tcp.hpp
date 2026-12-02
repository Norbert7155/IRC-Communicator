#pragma once

#include <chrono>
#include <errno.h>
#include <poll.h>
#include <string_view>
#include <sys/socket.h>

inline ssize_t odbierzTCP(int sock, char* bufor, size_t pojemnosc) {
    ssize_t wynik;
    do {
        wynik = recv(sock, bufor, pojemnosc, 0);
    } while (wynik == -1 && errno == EINTR);
    return wynik;
}

// Limit obejmuje wszystkie częściowe zapisy jednej ramki.
inline bool wyslijTCP(int sock, std::string_view dane) {
    using namespace std::chrono;
    const auto koniec = steady_clock::now() + seconds(2);
    while (!dane.empty()) {
        const auto teraz = steady_clock::now();
        if (teraz >= koniec) return false;

        const ssize_t wynik = send(sock, dane.data(), dane.size(), MSG_DONTWAIT | MSG_NOSIGNAL);
        if (wynik > 0) {
            dane.remove_prefix(static_cast<size_t>(wynik));
            continue;
        }
        if (wynik == 0) return false;
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return false;

        pollfd zdarzenie{sock, POLLOUT, 0};
        const auto pozostalo = ceil<milliseconds>(koniec - teraz);
        const int gotowy = poll(&zdarzenie, 1, static_cast<int>(pozostalo.count()));
        if (gotowy == -1 && errno == EINTR) continue;
        if (gotowy <= 0 || !(zdarzenie.revents & POLLOUT)) return false;
    }
    return true;
}
