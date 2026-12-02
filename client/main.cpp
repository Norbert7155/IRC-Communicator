#include "../common/protokol.hpp"
#include "../common/tcp.hpp"

#include <exception>
#include <thread>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/eventfd.h>
#include <unistd.h>

static bool odbieraj(int sock) {
    char bufor[pojemnoscLinii];
    size_t uzyte = 0;
    while (uzyte < sizeof(bufor)) {
        const auto odczyt = odbierzTCP(sock, bufor + uzyte, sizeof(bufor) - uzyte);
        if (odczyt == 0) {
            if (uzyte == 0) return true;
            fputs("Serwer zamknal polaczenie w trakcie odpowiedzi.\n", stderr);
            return false;
        }
        if (odczyt < 0) {
            perror("recv");
            return false;
        }
        uzyte += static_cast<size_t>(odczyt);
        while (const size_t dlugosc = znajdzDlugoscLinii(bufor, uzyte)) {
            fwrite(bufor, 1, dlugosc, stdout);
            fflush(stdout);
            uzyte -= dlugosc;
            memmove(bufor, bufor + dlugosc, uzyte);
        }
    }
    fputs("Odpowiedz serwera jest za dluga.\n", stderr);
    return false;
}

static bool wysylaj(int sock, int koniecOdbioru) {
    pollfd zdarzenia[] = {{koniecOdbioru, POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}};
    std::string linia;

    while (true) {
        if (poll(zdarzenia, 2, -1) == -1) {
            if (errno == EINTR) continue;
            perror("poll");
            return false;
        }
        if (zdarzenia[0].revents) return true;
        if (!(zdarzenia[1].revents & (POLLIN | POLLHUP))) {
            fputs("Blad wejscia standardowego.\n", stderr);
            return false;
        }

        char tekst[256];
        ssize_t odczyt;
        do {
            odczyt = read(STDIN_FILENO, tekst, sizeof(tekst));
        } while (odczyt < 0 && errno == EINTR);
        if (odczyt < 0) {
            perror("read");
            return false;
        }
        if (odczyt == 0 && linia.empty()) return true;

        // Przy EOF przetwórz również ostatnią linię bez Entera.
        if (odczyt == 0) {
            tekst[0] = '\n';
            odczyt = 1;
        }
        for (ssize_t i = 0; i < odczyt; ++i) {
            if (tekst[i] != '\n') {
                if (linia.size() == maksDlugoscTekstu + 1) {
                    fputs("Polecenie jest za dlugie.\n", stderr);
                    return false;
                }
                linia += tekst[i];
                continue;
            }

            if (!linia.empty() && linia.back() == '\r') linia.pop_back();
            if (linia.size() > maksDlugoscTekstu) {
                fputs("Polecenie jest za dlugie.\n", stderr);
                return false;
            }
            if (!wyslijTCP(sock, protokol::ramka(linia))) {
                fputs("Nie udalo sie wyslac polecenia.\n", stderr);
                return false;
            }
            if (linia == "QUIT") return true;
            linia.clear();
        }
    }
}

int main(int argc, char* argv[]) {
    if (argc > 3) {
        fputs("Uzycie: chat_client [port [adres_ipv4]]\n", stderr);
        return 1;
    }

    long port = 1335;
    if (argc >= 2) {
        const char* argument = argv[1];
        port = strtol(argument, nullptr, 10);
        if (port < 1 || port > 65535 ||
            argument[strspn(argument, "0123456789")] != '\0') {
            fputs("Port musi byc liczba calkowita od 1 do 65535.\n", stderr);
            return 1;
        }
    }

    int sock = ::socket(AF_INET, SOCK_STREAM, 0);
    if (sock == -1){
        perror("socket");
        return 1;
    }

    sockaddr_in adresSerwera{};
    adresSerwera.sin_family = AF_INET;
    adresSerwera.sin_port = htons(static_cast<uint16_t>(port));
    const char* adresIPv4 = argc == 3 ? argv[2] : "127.0.0.1";
    if (::inet_pton(AF_INET, adresIPv4, &adresSerwera.sin_addr) != 1) {
        fputs("Nie udalo sie ustawic adresu IPv4 serwera.\n", stderr);
        ::close(sock);
        return 1;
    }

    if (::connect(sock, reinterpret_cast<const sockaddr*>(&adresSerwera),
        sizeof(adresSerwera)) == -1) {
        perror("connect");
        ::close(sock);
        return 1;
    }

    puts("Polaczono z serwerem");
    const int koniecOdbioru = eventfd(0, EFD_CLOEXEC);
    if (koniecOdbioru == -1) {
        perror("eventfd");
        close(sock);
        return 1;
    }

    bool wynikOdbioru = false;
    std::thread odbiorca;
    try {
        odbiorca = std::thread([&] {
            wynikOdbioru = odbieraj(sock);
            int wynik;
            do {
                wynik = eventfd_write(koniecOdbioru, 1);
            } while (wynik == -1 && errno == EINTR);
        });
    } catch (const std::exception& blad) {
        fprintf(stderr, "Nie udalo sie uruchomic odbioru: %s\n", blad.what());
        close(koniecOdbioru);
        close(sock);
        return 1;
    }

    const bool wynikWysylania = wysylaj(sock, koniecOdbioru);
    shutdown(sock, wynikWysylania ? SHUT_WR : SHUT_RDWR);
    odbiorca.join();
    close(koniecOdbioru);
    close(sock);
    return wynikWysylania && wynikOdbioru ? 0 : 1;
}
