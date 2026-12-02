#pragma once

#include "../common/protokol.hpp"
#include "../common/tcp.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <unistd.h>
#include <vector>

class Polaczenie {
public:
    explicit Polaczenie(int sock) : sock_(sock) {}
    Polaczenie(const Polaczenie&) = delete;
    Polaczenie& operator=(const Polaczenie&) = delete;
    ~Polaczenie() { close(sock_); }

    int deskryptor() const { return sock_; }
    void przerwij() const { shutdown(sock_, SHUT_RDWR); }

    bool wyslij(std::string_view linia) {
        std::unique_lock<std::timed_mutex> blokada(zapis_, std::defer_lock);
        if (blokada.try_lock_for(std::chrono::seconds(2)) &&
            wyslijTCP(sock_, protokol::ramka(linia))) {
            return true;
        }
        przerwij();
        return false;
    }

private:
    const int sock_;
    std::timed_mutex zapis_;
};

using IdSesji = unsigned long long;

struct Odpowiedz {
    std::vector<std::string> linie;
    std::vector<std::shared_ptr<Polaczenie>> odbiorcy;
    std::string przekaz;
};

class Czat {
public:
    void dodaj(IdSesji id, const std::shared_ptr<Polaczenie>& polaczenie) {
        std::lock_guard<std::mutex> blokada(mutex_);
        sesje_.emplace(id, Sesja{polaczenie, {}});
    }

    void usun(IdSesji id) {
        std::lock_guard<std::mutex> blokada(mutex_);
        sesje_.erase(id);
        for (auto kanal = kanaly_.begin(); kanal != kanaly_.end();) {
            kanal->second.erase(id);
            if (kanal->second.empty()) kanal = kanaly_.erase(kanal);
            else ++kanal;
        }
    }

    Odpowiedz wykonaj(IdSesji id, const protokol::Wiadomosc& wiadomosc) {
        using protokol::Polecenie;
        std::lock_guard<std::mutex> blokada(mutex_);
        auto& sesja = sesje_.at(id);
        const std::string cel(wiadomosc.cel);
        Odpowiedz odpowiedz;

        switch (wiadomosc.polecenie) {
        case Polecenie::Nick:
            for (const auto& wpis : sesje_) {
                if (wpis.first != id && wpis.second.nick == cel) return blad("Nick jest zajety");
            }
            sesja.nick = cel;
            odpowiedz.linie.push_back("OK NICK " + cel);
            break;
        case Polecenie::Join:
            if (sesja.nick.empty()) return blad("Najpierw ustaw NICK");
            if (!kanaly_[cel].insert(id).second) return blad("Juz nalezysz do kanalu");
            odpowiedz.linie.push_back("OK JOIN " + cel);
            break;
        case Polecenie::Part: {
            auto kanal = kanaly_.find(cel);
            if (kanal == kanaly_.end() || kanal->second.erase(id) == 0) {
                return blad("Nie nalezysz do kanalu");
            }
            if (kanal->second.empty()) kanaly_.erase(kanal);
            odpowiedz.linie.push_back("OK PART " + cel);
            break;
        }
        case Polecenie::Users:
            for (const auto& wpis : sesje_) {
                if (!wpis.second.nick.empty()) odpowiedz.linie.push_back("USER " + wpis.second.nick);
            }
            odpowiedz.linie.emplace_back("END USERS");
            break;
        case Polecenie::List:
            for (const auto& kanal : kanaly_) {
                odpowiedz.linie.push_back("CHANNEL " + kanal.first + " " +
                                          std::to_string(kanal.second.size()));
            }
            odpowiedz.linie.emplace_back("END LIST");
            break;
        case Polecenie::Privmsg:
            return przygotujPrzekaz(id, sesja.nick, cel, wiadomosc.tresc);
        case Polecenie::Quit:
            odpowiedz.linie.emplace_back("BYE");
            break;
        case Polecenie::Nieznane:
            return blad("Nieznane polecenie");
        }
        return odpowiedz;
    }

private:
    struct Sesja {
        std::shared_ptr<Polaczenie> polaczenie;
        std::string nick;
    };

    static Odpowiedz blad(std::string_view opis) {
        return {{"ERR " + std::string(opis)}, {}, {}};
    }

    // Wywoływana pod blokadą rejestru. Zapis do sieci następuje po jej zwolnieniu.
    Odpowiedz przygotujPrzekaz(IdSesji id, const std::string& nick,
                              const std::string& cel, std::string_view tresc) {
        if (nick.empty()) return blad("Najpierw ustaw NICK");
        Odpowiedz odpowiedz;
        odpowiedz.przekaz = ":" + nick + " PRIVMSG " + cel + " :" + std::string(tresc);
        if (odpowiedz.przekaz.size() > maksDlugoscTekstu) return blad("Wiadomosc jest za dluga");

        if (cel.front() == '#') {
            const auto kanal = kanaly_.find(cel);
            if (kanal == kanaly_.end() || kanal->second.count(id) == 0) {
                return blad("Nie nalezysz do kanalu");
            }
            for (const auto uczestnik : kanal->second) {
                if (uczestnik != id) odpowiedz.odbiorcy.push_back(sesje_.at(uczestnik).polaczenie);
            }
        } else {
            for (const auto& wpis : sesje_) {
                if (wpis.second.nick == cel) {
                    odpowiedz.odbiorcy.push_back(wpis.second.polaczenie);
                    break;
                }
            }
            if (odpowiedz.odbiorcy.empty()) return blad("Nie ma takiego uzytkownika");
        }
        return odpowiedz;
    }

    std::mutex mutex_;
    std::map<IdSesji, Sesja> sesje_;
    std::map<std::string, std::set<IdSesji>> kanaly_;
};
