#pragma once

#include "linia.hpp"

#include <string>
#include <string_view>

namespace protokol {

enum class Polecenie { Nick, Join, Part, Privmsg, List, Users, Quit, Nieznane };

struct Wiadomosc {
    Polecenie polecenie = Polecenie::Nieznane;
    std::string_view cel;
    std::string_view tresc;
    const char* blad = nullptr;
};

inline bool poprawnaNazwa(std::string_view nazwa, bool kanal) {
    if (kanal) {
        if (nazwa.empty() || nazwa.front() != '#') {
            return false;
        }
        nazwa.remove_prefix(1);
    }
    return !nazwa.empty() && nazwa.size() <= 24 &&
           nazwa.find_first_not_of(
               "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") ==
               std::string_view::npos;
}

inline Wiadomosc parsuj(std::string_view linia) {
    if (linia.find_first_of("\r\n\0", 0, 3) != std::string_view::npos) {
        return {Polecenie::Nieznane, {}, {}, "Niedozwolony znak"};
    }
    const auto spacja = linia.find(' ');
    const auto nazwa = linia.substr(0, spacja);
    const auto argument = spacja == std::string_view::npos
        ? std::string_view{} : linia.substr(spacja + 1);
    Wiadomosc wynik;
    if (nazwa == "NICK") wynik.polecenie = Polecenie::Nick;
    else if (nazwa == "JOIN") wynik.polecenie = Polecenie::Join;
    else if (nazwa == "PART") wynik.polecenie = Polecenie::Part;
    else if (nazwa == "PRIVMSG") wynik.polecenie = Polecenie::Privmsg;
    else if (nazwa == "LIST") wynik.polecenie = Polecenie::List;
    else if (nazwa == "USERS") wynik.polecenie = Polecenie::Users;
    else if (nazwa == "QUIT") wynik.polecenie = Polecenie::Quit;

    switch (wynik.polecenie) {
    case Polecenie::Nick:
    case Polecenie::Join:
    case Polecenie::Part:
        if (!poprawnaNazwa(argument, wynik.polecenie != Polecenie::Nick)) {
            wynik.blad = "Niepoprawna nazwa";
        }
        wynik.cel = argument;
        break;
    case Polecenie::Privmsg: {
        const auto separator = argument.find(" :");
        if (separator == std::string_view::npos || separator + 2 == argument.size()) {
            wynik.blad = "Uzycie: PRIVMSG odbiorca :tresc";
            break;
        }
        wynik.cel = argument.substr(0, separator);
        wynik.tresc = argument.substr(separator + 2);
        if (!poprawnaNazwa(wynik.cel, !wynik.cel.empty() && wynik.cel.front() == '#')) {
            wynik.blad = "Niepoprawny odbiorca";
        }
        break;
    }
    case Polecenie::List:
    case Polecenie::Users:
    case Polecenie::Quit:
        if (spacja != std::string_view::npos) wynik.blad = "Zbedne argumenty";
        break;
    case Polecenie::Nieznane:
        wynik.blad = "Nieznane polecenie";
        break;
    }
    return wynik;
}

inline std::string ramka(std::string_view linia) {
    return std::string(linia) + "\r\n";
}

} // namespace protokol
