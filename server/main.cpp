#include "czat.hpp"

#include <atomic>
#include <exception>
#include <list>
#include <thread>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/signalfd.h>
#include <netinet/in.h>
#include <unistd.h>

static bool obsluzKlienta(Polaczenie& klient, Czat& czat, IdSesji id) {
    if (!klient.wyslij("Witaj na serwerze!")) return false;

    char bufor[pojemnoscLinii];
    size_t uzyte = 0;
    while (uzyte < sizeof(bufor)) {
        const auto odczyt = odbierzTCP(klient.deskryptor(), bufor + uzyte, sizeof(bufor) - uzyte);
        if (odczyt <= 0) return false;
        uzyte += static_cast<size_t>(odczyt);

        while (const size_t dlugosc = znajdzDlugoscLinii(bufor, uzyte)) {
            const auto wiadomosc = protokol::parsuj(std::string_view(bufor, dlugosc - 2));
            if (wiadomosc.blad) {
                if (!klient.wyslij("ERR " + std::string(wiadomosc.blad))) return false;
            } else {
                if (wiadomosc.polecenie == protokol::Polecenie::Quit) return true;
                const auto odpowiedz = czat.wykonaj(id, wiadomosc);
                for (const auto& linia : odpowiedz.linie) {
                    if (!klient.wyslij(linia)) return false;
                }
                bool dostarczono = true;
                for (const auto& odbiorca : odpowiedz.odbiorcy) {
                    if (!odbiorca->wyslij(odpowiedz.przekaz)) dostarczono = false;
                }
                if (!dostarczono && !klient.wyslij("ERR Nie dostarczono do wszystkich odbiorcow")) {
                    return false;
                }
            }

            uzyte -= dlugosc;
            memmove(bufor, bufor + dlugosc, uzyte);
        }
    }

    klient.wyslij("ERR Wiadomosc jest za dluga");
    return false;
}

class ClientSession {
public:
    ClientSession(const std::shared_ptr<Polaczenie>& polaczenie, IdSesji id, Czat& czat)
        : polaczenie_(polaczenie), watek_([this, id, &czat] {
            printf("Klient %llu sie polaczyl\n", id);
            try {
                czat.dodaj(id, polaczenie_);
                const bool quit = obsluzKlienta(*polaczenie_, czat, id);
                czat.usun(id);
                if (quit) polaczenie_->wyslij("BYE");
            } catch (const std::exception& blad) {
                czat.usun(id);
                fprintf(stderr, "Blad sesji: %s\n", blad.what());
            }
            polaczenie_->przerwij();
            printf("Klient %llu sie rozlaczyl\n", id);
            zakonczona_.store(true);
        }) {}

    ~ClientSession() { watek_.join(); }
    bool zakonczona() const { return zakonczona_.load(); }
    void przerwij() const { polaczenie_->przerwij(); }

private:
    const std::shared_ptr<Polaczenie> polaczenie_;
    std::atomic<bool> zakonczona_{false};
    std::thread watek_;
};

class ClientManager {
public:
    ~ClientManager() {
        for (const auto& sesja : sesje_) sesja.przerwij();
    }

    void dodaj(int klient) {
        std::shared_ptr<Polaczenie> polaczenie;
        try {
            polaczenie = std::make_shared<Polaczenie>(klient);
        } catch (...) {
            close(klient);
            throw;
        }
        sesje_.emplace_back(polaczenie, nastepnyId_++, czat_);
    }

    void usunZakonczone() {
        sesje_.remove_if([](const ClientSession& sesja) { return sesja.zakonczona(); });
    }

private:
    Czat czat_;
    std::list<ClientSession> sesje_;
    IdSesji nastepnyId_ = 1;
};

static int przyjmujKlientow(int sock, int sygnaly) {
    ClientManager klienci;
    pollfd zdarzenia[] = {{sygnaly, POLLIN, 0}, {sock, POLLIN, 0}};
    const int okresSprzataniaMs = 100;

    while (true) {
        klienci.usunZakonczone();
        if (poll(zdarzenia, 2, okresSprzataniaMs) == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("poll");
            return 1;
        }
        if (zdarzenia[0].revents & POLLIN) {
            return 0;
        }
        const short blad = POLLERR | POLLHUP | POLLNVAL;
        if ((zdarzenia[0].revents | zdarzenia[1].revents) & blad) {
            fputs("Blad deskryptora w petli serwera.\n", stderr);
            return 1;
        }
        if (!(zdarzenia[1].revents & POLLIN)) {
            continue;
        }

        const int klient = accept(sock, nullptr, nullptr);
        if (klient == -1) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK ||
                errno == ECONNABORTED) {
                continue;
            }
            perror("accept");
            return 1;
        }

        try {
            klienci.dodaj(klient);
        } catch (const std::exception& bladSesji) {
            fprintf(stderr, "Nie udalo sie uruchomic sesji: %s\n", bladSesji.what());
        }
    }
}

int main(int argc, char* argv[]) {
    if (argc > 2) {
        fprintf(stderr, "Uzycie: %s [port]\n", argv[0]);
        return 1;
    }

    long port = 1335;
    if (argc == 2) {
        const char* argument = argv[1];
        if (argument[0] == '\0' || argument[strspn(argument, "0123456789")] != '\0') {
            fputs("Port musi byc liczba calkowita od 1 do 65535.\n", stderr);
            return 1;
        }

        port = strtol(argument, nullptr, 10);
        if (port < 1 || port > 65535) {
            fputs("Port musi byc liczba calkowita od 1 do 65535.\n", stderr);
            return 1;
        }
    }

    sigset_t maska;
    sigemptyset(&maska);
    sigaddset(&maska, SIGINT);
    sigaddset(&maska, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &maska, nullptr) == -1) {
        perror("sigprocmask");
        return 1;
    }

    int sock = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);

    if (sock == -1) {
        perror("socket");
        return 1;
    }

    sockaddr_in adresSerwera{};
    adresSerwera.sin_family = AF_INET;
    adresSerwera.sin_port = htons(static_cast<uint16_t>(port));
    adresSerwera.sin_addr.s_addr = INADDR_ANY;

    if (bind(sock, (sockaddr*)&adresSerwera, sizeof(adresSerwera)) == -1) {
        perror("bind");
        close(sock);
        return 1;
    }

    if (listen(sock, 10) == -1) {
        perror("listen");
        close(sock);
        return 1;
    }

    const int sygnaly = signalfd(-1, &maska, SFD_CLOEXEC);
    if (sygnaly == -1) {
        perror("signalfd");
        close(sock);
        return 1;
    }

    const int wynik = przyjmujKlientow(sock, sygnaly);
    close(sygnaly);
    close(sock);
    return wynik;
}
