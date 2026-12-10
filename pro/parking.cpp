// ============================================================================
// SMART PARKING MANAGEMENT SYSTEM  (C++17, one file, no external libraries)
// Build : clang++ -std=c++17 parking.cpp -o parking
// Run   : ./parking     then open  http://localhost:8080
// Login : admin / admin123          Records are saved in ./data/*.txt
// The C++ program is BOTH the backend (all logic) and the web server.
// ============================================================================
#include <iostream>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <vector>
#include <map>
#include <memory>
#include <string>
#include <algorithm>
#include <ctime>
#include <cmath>
#include <csignal>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
using namespace std;

// ---- CONFIGURABLE SETTINGS: change rates (Rs per hour) and slot counts here ----
const double CAR_RATE = 50, BIKE_RATE = 30;
const int CAR_SLOTS = 10, BIKE_SLOTS = 6;

// ============================ EXCEPTION HIERARCHY ============================
class ParkingException : public runtime_error {           // INHERITANCE + EXCEPTIONS
public:
    int status;                                            // HTTP status for the API
    ParkingException(const string& m, int s) : runtime_error(m), status(s) {}
};
struct InvalidInput     : ParkingException { InvalidInput(const string& m)     : ParkingException(m, 400) {} };
struct NotFound         : ParkingException { NotFound(const string& m)         : ParkingException(m, 404) {} };
struct DuplicateVehicle : ParkingException { DuplicateVehicle(const string& m) : ParkingException(m, 409) {} };
struct SlotUnavailable  : ParkingException { SlotUnavailable(const string& m)  : ParkingException(m, 409) {} };
struct FileError        : ParkingException { FileError(const string& m)        : ParkingException(m, 500) {} };

// ================================ HELPERS ====================================
string fmt(time_t t) { if (!t) return "-"; char b[20]; strftime(b, 20, "%Y-%m-%d %H:%M", localtime(&t)); return b; }
string today() { return fmt(time(0)).substr(0, 10); }
string money(double d) { ostringstream o; o << fixed << setprecision(2) << d; return o.str(); }
string esc(const string& s) { string r; for (char c : s) { if (c == '"' || c == '\\') r += '\\'; if (c != '\n') r += c; } return r; }
string trim(string s) { while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back(); size_t i = 0; while (i < s.size() && isspace((unsigned char)s[i])) i++; return s.substr(i); }
string upper(string s) { for (auto& c : s) c = toupper((unsigned char)c); return s; }
vector<string> split(const string& s, char d) { vector<string> v; string p; stringstream ss(s); while (getline(ss, p, d)) v.push_back(p); return v; }
string err(const string& m) { return "{\"error\":\"" + esc(m) + "\"}"; }
string arr(const vector<string>& v) { string r = "["; for (size_t i = 0; i < v.size(); i++) r += (i ? "," : "") + v[i]; return r + "]"; }

// ================================== USERS ====================================
class User {                                               // ENCAPSULATION
    string username, password;
public:
    User() {}                                              // default constructor
    User(const string& u, const string& p) : username(u), password(p) {}   // parameterized
    virtual ~User() {}
    virtual string role() const { return "User"; }         // POLYMORPHISM (virtual)
    string getUsername() const { return username; }
    string getPassword() const { return password; }
    void setUsername(const string& u) {                    // validation inside setters
        bool ok = u.size() >= 3 && u.size() <= 20 && all_of(u.begin(), u.end(), [](char c) { return isalnum((unsigned char)c) || c == '_'; });
        if (!ok) throw InvalidInput("Username must be 3-20 letters, digits or underscores");
        username = u;
    }
    void setPassword(const string& p) {
        if (p.size() < 6 || p.size() > 40 || p.find_first_of("| \t\r\n") != string::npos)
            throw InvalidInput("Password must be 6-40 characters with no spaces or '|'");
        password = p;
    }
    bool check(const string& u, const string& p) const { return u == username && p == password; }
    // Change login details: needs the current password; nothing changes if any check fails.
    void changeCredentials(const string& current, const string& newUser, const string& newPass) {
        if (current != password) throw InvalidInput("Current password is incorrect");
        User temp(username, password);
        temp.setUsername(newUser);
        if (!newPass.empty()) temp.setPassword(newPass);
        username = temp.username; password = temp.password;
    }
};
class Admin : public User {                                // INHERITANCE
    static const char* file() { return "data/admin.txt"; }
public:
    Admin() : User("admin", "admin123") { load(); }        // default login unless a saved one exists
    string role() const override { return "Admin"; }
    void load() {                                          // FILE HANDLING
        ifstream f(file()); string line;
        if (!getline(f, line)) return;
        auto p = split(line, '|');
        if (p.size() != 2) return;
        try { setUsername(p[0]); setPassword(p[1]); } catch (exception&) { cerr << "Bad admin file, using default login\n"; }
    }
    void save() const {
        ofstream f(file());
        if (!f) throw FileError("Cannot write admin settings");
        f << getUsername() << '|' << getPassword() << '\n';
    }
};

// ================================= VEHICLES ==================================
class Vehicle {                                            // ABSTRACT BASE CLASS
    string reg, owner, contact;
public:
    Vehicle() {}
    Vehicle(const string& r, const string& o, const string& c) { setReg(r); setOwner(o); setContact(c); }
    virtual ~Vehicle() {}
    virtual string getType() const = 0;                    // PURE VIRTUAL
    virtual double getRate() const = 0;                    // PURE VIRTUAL
    string getReg() const { return reg; }
    string getOwner() const { return owner; }
    string getContact() const { return contact; }
    void setReg(string r) {                                // validation inside setters
        r = upper(trim(r));
        if (r.size() < 4 || r.size() > 12) throw InvalidInput("Registration number must be 4-12 characters");
        for (char c : r) if (!isalnum((unsigned char)c) && c != '-') throw InvalidInput("Registration number may contain letters, digits and '-' only");
        reg = r;
    }
    void setOwner(string o) {
        o = trim(o);
        if (o.empty() || o.find('|') != string::npos) throw InvalidInput("A valid owner name is required");
        owner = o;
    }
    void setContact(string c) {
        c = trim(c);
        bool ok = c.size() >= 10 && c.size() <= 13 && all_of(c.begin(), c.end(), [](char ch) { return isdigit((unsigned char)ch) || ch == '+'; });
        if (!ok) throw InvalidInput("Contact number must be 10-13 digits");
        contact = c;
    }
    bool operator==(const Vehicle& o) const { return reg == o.reg; }   // OPERATOR OVERLOADING
};
class Car : public Vehicle {
public:
    Car() {}
    Car(const string& r, const string& o, const string& c) : Vehicle(r, o, c) {}
    string getType() const override { return "Car"; }
    double getRate() const override { return CAR_RATE; }
};
class Bike : public Vehicle {
public:
    Bike() {}
    Bike(const string& r, const string& o, const string& c) : Vehicle(r, o, c) {}
    string getType() const override { return "Bike"; }
    double getRate() const override { return BIKE_RATE; }
};

// ============================== SLOTS & TICKETS ==============================
class ParkingSlot {
    string id, type, reg; bool occupied = false;
public:
    ParkingSlot() {}
    ParkingSlot(const string& i, const string& t) : id(i), type(t) {}
    string getId() const { return id; }
    string getType() const { return type; }
    string getReg() const { return reg; }
    bool isOccupied() const { return occupied; }
    void occupy(const string& r) { if (occupied) throw SlotUnavailable("Slot " + id + " is already occupied"); occupied = true; reg = r; }
    void release() { occupied = false; reg = ""; }
};
class ParkingTicket {
    int id = 0; string reg, type, slot, status = "Active"; time_t in = 0, out = 0; double fee = 0;
public:
    ParkingTicket() {}
    ParkingTicket(int i, const string& r, const string& t, const string& s, time_t e) : id(i), reg(r), type(t), slot(s), in(e) {}
    int getId() const { return id; }
    string getReg() const { return reg; }
    string getType() const { return type; }
    string getSlot() const { return slot; }
    string getStatus() const { return status; }
    time_t getIn() const { return in; }
    time_t getOut() const { return out; }
    double getFee() const { return fee; }
    void setOut(time_t o) { out = o; }
    void setFee(double f) { if (f < 0) throw InvalidInput("Fee cannot be negative"); fee = f; }
    void setStatus(const string& s) { status = s; }
    void close(time_t o, double f) { setOut(o); setFee(f); setStatus("Closed"); }
    bool operator==(const ParkingTicket& o) const { return id == o.id; }   // OPERATOR OVERLOADING
};

// ================================= PAYMENTS ==================================
class Payment {                                            // ABSTRACT BASE CLASS
    int id, ticketId; double amount; time_t when;
public:
    Payment(int i = 0, int t = 0, double a = 0, time_t w = 0) : id(i), ticketId(t), amount(a), when(w) {}
    virtual ~Payment() {}
    virtual bool processPayment() = 0;                     // PURE VIRTUAL
    virtual string method() const = 0;
    virtual string ref() const = 0;
    int getId() const { return id; }
    int getTicketId() const { return ticketId; }
    double getAmount() const { return amount; }
    time_t getWhen() const { return when; }
};
class CashPayment : public Payment {
public:
    CashPayment(int i = 0, int t = 0, double a = 0, time_t w = 0) : Payment(i, t, a, w) {}
    bool processPayment() override { return getAmount() > 0; }
    string method() const override { return "Cash"; }
    string ref() const override { return "-"; }
};
class CardPayment : public Payment {                       // simulated: no real bank
    string card;
public:
    CardPayment(int i = 0, int t = 0, double a = 0, time_t w = 0, const string& c = "") : Payment(i, t, a, w), card(c) {}
    bool processPayment() override {
        if (card.size() != 16 || !all_of(card.begin(), card.end(), [](char ch) { return isdigit((unsigned char)ch); }))
            throw InvalidInput("Card number must be 16 digits (simulation only)");
        card = card.substr(12);                            // keep last 4 digits only
        return getAmount() > 0;
    }
    string method() const override { return "Card"; }
    string ref() const override { return card.empty() ? "-" : card; }
};

// ============================ PARKING MANAGER ================================
class ParkingManager {
    vector<unique_ptr<Vehicle>> vehicles;                  // STL VECTORS hold the objects
    vector<ParkingSlot> slots;
    vector<ParkingTicket> tickets;
    vector<unique_ptr<Payment>> payments;
    int nextTicket = 1001, nextPay = 1;

    Vehicle* findVehicle(const string& reg) { for (auto& v : vehicles) if (v->getReg() == reg) return v.get(); return nullptr; }
    ParkingTicket* activeTicket(const string& reg) { for (auto& t : tickets) if (t.getReg() == reg && t.getStatus() == "Active") return &t; return nullptr; }
    ParkingSlot* slotById(const string& id) { for (auto& s : slots) if (s.getId() == id) return &s; return nullptr; }

    // ---------- FILE HANDLING ----------
    static void writeFile(const string& path, const string& text) {
        ofstream f(path);
        if (!f) throw FileError("Cannot write " + path);
        f << text;
    }
    void save() {
        ostringstream a, b, c;
        for (auto& v : vehicles) a << v->getType() << '|' << v->getReg() << '|' << v->getOwner() << '|' << v->getContact() << '\n';
        for (auto& t : tickets) b << t.getId() << '|' << t.getReg() << '|' << t.getType() << '|' << t.getSlot() << '|' << t.getIn() << '|' << t.getOut() << '|' << money(t.getFee()) << '|' << t.getStatus() << '\n';
        for (auto& p : payments) c << p->getId() << '|' << p->getTicketId() << '|' << p->method() << '|' << money(p->getAmount()) << '|' << p->getWhen() << '|' << p->ref() << '\n';
        writeFile("data/vehicles.txt", a.str());
        writeFile("data/tickets.txt", b.str());
        writeFile("data/payments.txt", c.str());
    }
    void load() {
        string line;
        ifstream fv("data/vehicles.txt");
        while (getline(fv, line)) {
            auto p = split(line, '|'); if (p.size() < 4) continue;
            try {
                if (p[0] == "Car") vehicles.push_back(make_unique<Car>(p[1], p[2], p[3]));
                else vehicles.push_back(make_unique<Bike>(p[1], p[2], p[3]));
            } catch (exception& e) { cerr << "Skipped bad vehicle record: " << e.what() << "\n"; }
        }
        ifstream ft("data/tickets.txt");
        while (getline(ft, line)) {
            auto p = split(line, '|'); if (p.size() < 8) continue;
            try {
                ParkingTicket t(stoi(p[0]), p[1], p[2], p[3], (time_t)stoll(p[4]));
                t.setOut((time_t)stoll(p[5])); t.setFee(stod(p[6])); t.setStatus(p[7]);
                nextTicket = max(nextTicket, t.getId() + 1);
                if (t.getStatus() == "Active") if (auto* s = slotById(t.getSlot())) s->occupy(t.getReg());
                tickets.push_back(t);
            } catch (exception& e) { cerr << "Skipped bad ticket record: " << e.what() << "\n"; }
        }
        ifstream fp("data/payments.txt");
        while (getline(fp, line)) {
            auto p = split(line, '|'); if (p.size() < 6) continue;
            try {
                int id = stoi(p[0]), tid = stoi(p[1]); double amt = stod(p[3]); time_t w = (time_t)stoll(p[4]);
                if (p[2] == "Card") payments.push_back(make_unique<CardPayment>(id, tid, amt, w, p[5] == "-" ? "" : p[5]));
                else payments.push_back(make_unique<CashPayment>(id, tid, amt, w));
                nextPay = max(nextPay, id + 1);
            } catch (exception& e) { cerr << "Skipped bad payment record: " << e.what() << "\n"; }
        }
    }

    string ticketJson(const ParkingTicket& t) const {
        return "{\"id\":" + to_string(t.getId()) + ",\"reg\":\"" + esc(t.getReg()) + "\",\"type\":\"" + t.getType() + "\",\"slot\":\"" + t.getSlot() +
               "\",\"in\":\"" + fmt(t.getIn()) + "\",\"out\":\"" + fmt(t.getOut()) + "\",\"fee\":" + money(t.getFee()) + ",\"status\":\"" + t.getStatus() + "\"}";
    }
    string paymentJson(const Payment& p) const {
        return "{\"id\":" + to_string(p.getId()) + ",\"ticket\":" + to_string(p.getTicketId()) + ",\"method\":\"" + p.method() + "\",\"amount\":" + money(p.getAmount()) +
               ",\"time\":\"" + fmt(p.getWhen()) + "\",\"ref\":\"" + esc(p.ref()) + "\"}";
    }

public:
    ParkingManager() {
        mkdir("data", 0755);
        for (int i = 1; i <= CAR_SLOTS; i++)  slots.emplace_back("C" + to_string(i), "Car");
        for (int i = 1; i <= BIKE_SLOTS; i++) slots.emplace_back("B" + to_string(i), "Bike");
        load();
    }

    // ---------- FUNCTION OVERLOADING: three calculateFee versions ----------
    double calculateFee(const Vehicle& v, int hours) const { return hours * v.getRate(); }
    double calculateFee(const Vehicle& v, double hours) const { return calculateFee(v, (int)ceil(hours)); }   // part hours round UP
    double calculateFee(const string& type, int hours) const { return hours * (type == "Car" ? CAR_RATE : BIKE_RATE); }

    void registerVehicle(const string& reg, const string& owner, const string& contact, const string& type) {
        unique_ptr<Vehicle> v;
        if (type == "Car") v = make_unique<Car>(reg, owner, contact);
        else if (type == "Bike") v = make_unique<Bike>(reg, owner, contact);
        else throw InvalidInput("Vehicle type must be Car or Bike");
        if (findVehicle(v->getReg())) throw DuplicateVehicle("Vehicle " + v->getReg() + " is already registered");
        vehicles.push_back(move(v));
        save();
    }
    void updateVehicle(const string& reg, const string& owner, const string& contact) {
        Vehicle* v = findVehicle(upper(trim(reg)));
        if (!v) throw NotFound("Vehicle not found");
        v->setOwner(owner); v->setContact(contact);
        save();
    }
    string entry(const string& regIn) {
        string reg = upper(trim(regIn));
        Vehicle* v = findVehicle(reg);
        if (!v) throw NotFound("Vehicle " + reg + " is not registered. Register it first");
        if (activeTicket(reg)) throw DuplicateVehicle("Vehicle " + reg + " is already parked");
        for (auto& s : slots)
            if (s.getType() == v->getType() && !s.isOccupied()) {
                s.occupy(reg);
                tickets.emplace_back(nextTicket++, reg, v->getType(), s.getId(), time(0));
                save();
                return ticketJson(tickets.back());
            }
        throw SlotUnavailable("No free " + v->getType() + " slot available");
    }
    string exitVehicle(const string& regIn, const string& method, const string& card, double demoHours) {
        string reg = upper(trim(regIn));
        Vehicle* v = findVehicle(reg);
        ParkingTicket* t = activeTicket(reg);
        if (!v || !t) throw NotFound("No active parking ticket for " + reg);
        time_t now = time(0);
        double hours = demoHours > 0 ? demoHours : difftime(now, t->getIn()) / 3600.0;
        hours = max(1.0, hours);                               // minimum 1 hour
        double fee = calculateFee(*v, hours);                  // uses the double overload
        unique_ptr<Payment> p;
        if (method == "Card") p = make_unique<CardPayment>(nextPay, t->getId(), fee, now, card);
        else if (method == "Cash") p = make_unique<CashPayment>(nextPay, t->getId(), fee, now);
        else throw InvalidInput("Payment method must be Cash or Card");
        if (!p->processPayment()) throw InvalidInput("Payment failed");   // RUNTIME POLYMORPHISM
        nextPay++;
        slotById(t->getSlot())->release();
        t->close(now, fee);
        payments.push_back(move(p));
        save();
        return "{\"ticket\":" + ticketJson(*t) + ",\"hours\":" + to_string((int)ceil(hours)) + ",\"rate\":" + money(v->getRate()) +
               ",\"owner\":\"" + esc(v->getOwner()) + "\",\"payment\":" + paymentJson(*payments.back()) + "}";
    }

    // ---------- JSON views used by the website ----------
    string slotsJson() const {
        vector<string> v;
        for (auto& s : slots) v.push_back("{\"id\":\"" + s.getId() + "\",\"type\":\"" + s.getType() + "\",\"occupied\":" + (s.isOccupied() ? "true" : "false") + ",\"reg\":\"" + esc(s.getReg()) + "\"}");
        return arr(v);
    }
    string vehiclesJson(const string& q) {
        vector<string> v; string Q = upper(q);
        for (auto& x : vehicles) {
            if (!Q.empty() && upper(x->getReg()).find(Q) == string::npos && upper(x->getOwner()).find(Q) == string::npos) continue;
            ParkingTicket* t = activeTicket(x->getReg());
            v.push_back("{\"reg\":\"" + esc(x->getReg()) + "\",\"owner\":\"" + esc(x->getOwner()) + "\",\"contact\":\"" + esc(x->getContact()) + "\",\"type\":\"" + x->getType() +
                        "\",\"slot\":\"" + (t ? t->getSlot() : "-") + "\",\"entry\":\"" + (t ? fmt(t->getIn()) : "-") + "\"}");
        }
        return arr(v);
    }
    string historyJson(const string& q) const {
        vector<string> v; string Q = upper(q);
        for (auto it = tickets.rbegin(); it != tickets.rend(); ++it)
            if (Q.empty() || upper(it->getReg()).find(Q) != string::npos) v.push_back(ticketJson(*it));
        return arr(v);
    }
    string paymentsJson() const { vector<string> v; for (auto it = payments.rbegin(); it != payments.rend(); ++it) v.push_back(paymentJson(**it)); return arr(v); }
    string dashboard() const {
        int occ = 0, co = 0, bo = 0; double rev = 0; string d = today();
        for (auto& s : slots) if (s.isOccupied()) { occ++; (s.getType() == "Car" ? co : bo)++; }
        for (auto& p : payments) if (fmt(p->getWhen()).substr(0, 10) == d) rev += p->getAmount();
        vector<string> rt, rp;
        for (auto it = tickets.rbegin(); it != tickets.rend() && rt.size() < 6; ++it) rt.push_back(ticketJson(*it));
        for (auto it = payments.rbegin(); it != payments.rend() && rp.size() < 5; ++it) rp.push_back(paymentJson(**it));
        return "{\"total\":" + to_string(slots.size()) + ",\"occupied\":" + to_string(occ) + ",\"available\":" + to_string(slots.size() - occ) + ",\"vehicles\":" + to_string(vehicles.size()) +
               ",\"revenue\":" + money(rev) + ",\"carOcc\":" + to_string(co) + ",\"carTotal\":" + to_string(CAR_SLOTS) + ",\"bikeOcc\":" + to_string(bo) + ",\"bikeTotal\":" + to_string(BIKE_SLOTS) +
               ",\"recent\":" + arr(rt) + ",\"payments\":" + arr(rp) + "}";
    }
    string reportsJson() const {
        map<string, pair<double, int>> daily, monthly;
        for (auto& p : payments) {
            string d = fmt(p->getWhen()).substr(0, 10);
            daily[d].first += p->getAmount(); daily[d].second++;
            monthly[d.substr(0, 7)].first += p->getAmount(); monthly[d.substr(0, 7)].second++;
        }
        auto build = [](const map<string, pair<double, int>>& m) {
            vector<string> v;
            for (auto it = m.rbegin(); it != m.rend(); ++it) v.push_back("{\"period\":\"" + it->first + "\",\"revenue\":" + money(it->second.first) + ",\"count\":" + to_string(it->second.second) + "}");
            return arr(v);
        };
        int cars = 0, bikes = 0; for (auto& v : vehicles) (v->getType() == "Car" ? cars : bikes)++;
        return "{\"daily\":" + build(daily) + ",\"monthly\":" + build(monthly) + ",\"cars\":" + to_string(cars) + ",\"bikes\":" + to_string(bikes) + "}";
    }
};

// ============================ HTTP SERVER LAYER ==============================
struct Req { string method, path, query, body, token; };

string urlDecode(const string& s) {
    string r;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '+') r += ' ';
        else if (s[i] == '%' && i + 2 < s.size()) { r += (char)stoi(s.substr(i + 1, 2), nullptr, 16); i += 2; }
        else r += s[i];
    }
    return r;
}
string qget(const string& query, const string& key) {
    for (auto& kv : split(query, '&')) { auto p = split(kv, '='); if (p.size() == 2 && p[0] == key) return urlDecode(p[1]); }
    return "";
}
string jget(const string& b, const string& k) {            // tiny reader for flat JSON bodies
    size_t p = b.find("\"" + k + "\""); if (p == string::npos) return "";
    p = b.find(':', p); if (p == string::npos) return ""; p++;
    while (p < b.size() && b[p] == ' ') p++;
    if (p < b.size() && b[p] == '"') { string v; for (size_t e = p + 1; e < b.size() && b[e] != '"'; e++) { if (b[e] == '\\' && e + 1 < b.size()) e++; v += b[e]; } return v; }
    size_t e = b.find_first_of(",}", p); return trim(b.substr(p, e - p));
}
bool readRequest(int fd, Req& r) {
    string data; char buf[4096]; size_t he;
    while ((he = data.find("\r\n\r\n")) == string::npos) {
        ssize_t n = recv(fd, buf, sizeof buf, 0); if (n <= 0 || data.size() > (1 << 20)) return false; data.append(buf, n);
    }
    istringstream hs(data.substr(0, he)); string line, target; getline(hs, line);
    istringstream ls(line); ls >> r.method >> target;
    size_t cl = 0;
    while (getline(hs, line)) {
        string low = line; transform(low.begin(), low.end(), low.begin(), ::tolower);
        if (low.rfind("content-length:", 0) == 0) cl = stoul(trim(line.substr(15)));
        if (low.rfind("x-token:", 0) == 0) r.token = trim(line.substr(8));
    }
    while (data.size() - (he + 4) < cl) { ssize_t n = recv(fd, buf, sizeof buf, 0); if (n <= 0) return false; data.append(buf, n); }
    r.body = data.substr(he + 4, cl);
    size_t q = target.find('?'); r.path = target.substr(0, q); r.query = q == string::npos ? "" : target.substr(q + 1);
    return true;
}
void reply(int fd, int code, const string& type, const string& body) {
    string st = code == 200 ? "OK" : code == 201 ? "Created" : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized" : code == 404 ? "Not Found" : code == 409 ? "Conflict" : "Internal Server Error";
    string out = "HTTP/1.1 " + to_string(code) + " " + st + "\r\nContent-Type: " + type + "\r\nContent-Length: " + to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    size_t off = 0;
    while (off < out.size()) { ssize_t n = send(fd, out.data() + off, out.size() - off, 0); if (n <= 0) break; off += n; }
}

extern const char* PAGE;                                   // dashboard HTML (bottom of file)

pair<int, string> route(ParkingManager& m, Admin& admin, string& token, const Req& r) {
    const string& b = r.body;
    try {                                                  // EXCEPTION HANDLING: every error -> proper HTTP status
        if (r.path == "/api/login" && r.method == "POST") {
            if (!admin.check(jget(b, "username"), jget(b, "password"))) return {401, err("Wrong username or password")};
            token = "tk" + to_string(rand()) + to_string(time(0));
            return {200, "{\"token\":\"" + token + "\",\"role\":\"" + admin.role() + "\"}"};
        }
        if (token.empty() || r.token != token) return {401, err("Please log in")};
        if (r.path == "/api/settings" && r.method == "GET")
            return {200, "{\"username\":\"" + esc(admin.getUsername()) + "\",\"role\":\"" + admin.role() + "\",\"carRate\":" + money(CAR_RATE) + ",\"bikeRate\":" + money(BIKE_RATE) +
                         ",\"carSlots\":" + to_string(CAR_SLOTS) + ",\"bikeSlots\":" + to_string(BIKE_SLOTS) + "}"};
        if (r.path == "/api/settings" && r.method == "POST") {
            admin.changeCredentials(jget(b, "currentPassword"), jget(b, "username"), jget(b, "newPassword"));
            admin.save();
            token.clear();                                 // force a fresh login with the new details
            return {200, "{\"ok\":true}"};
        }
        if (r.path == "/api/dashboard" && r.method == "GET") return {200, m.dashboard()};
        if (r.path == "/api/slots" && r.method == "GET") return {200, m.slotsJson()};
        if (r.path == "/api/vehicles" && r.method == "GET") return {200, m.vehiclesJson(qget(r.query, "q"))};
        if (r.path == "/api/vehicles" && r.method == "POST") { m.registerVehicle(jget(b, "reg"), jget(b, "owner"), jget(b, "contact"), jget(b, "type")); return {201, "{\"ok\":true}"}; }
        if (r.path == "/api/vehicles" && r.method == "PUT") { m.updateVehicle(jget(b, "reg"), jget(b, "owner"), jget(b, "contact")); return {200, "{\"ok\":true}"}; }
        if (r.path == "/api/entry" && r.method == "POST") return {201, m.entry(jget(b, "reg"))};
        if (r.path == "/api/exit" && r.method == "POST") {
            double dh = 0; string s = jget(b, "demoHours"); if (!s.empty()) { try { dh = stod(s); } catch (...) { throw InvalidInput("Demo hours must be a number"); } }
            return {200, m.exitVehicle(jget(b, "reg"), jget(b, "method"), jget(b, "card"), dh)};
        }
        if (r.path == "/api/history" && r.method == "GET") return {200, m.historyJson(qget(r.query, "q"))};
        if (r.path == "/api/payments" && r.method == "GET") return {200, m.paymentsJson()};
        if (r.path == "/api/reports" && r.method == "GET") return {200, m.reportsJson()};
        return {404, err("Unknown endpoint")};
    } catch (ParkingException& e) { return {e.status, err(e.what())};
    } catch (exception& e) { return {500, err(e.what())}; }
}

int main() {
    signal(SIGPIPE, SIG_IGN);
    srand(time(0));
    ParkingManager manager;
    Admin admin; string token;
    int srv = socket(AF_INET, SOCK_STREAM, 0), yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons(8080);
    if (::bind(srv, (sockaddr*)&a, sizeof a) < 0 || ::listen(srv, 16) < 0) { cerr << "Cannot start server on port 8080 (is it already running?)\n"; return 1; }
    cout << "Smart Parking running at http://localhost:8080   (login: admin / admin123)\n";
    while (true) {
        int fd = accept(srv, nullptr, nullptr); if (fd < 0) continue;
        Req r;
        if (readRequest(fd, r)) {
            if (r.method == "GET" && (r.path == "/" || r.path == "/index.html")) reply(fd, 200, "text/html; charset=utf-8", PAGE);
            else { auto res = route(manager, admin, token, r); reply(fd, res.first, "application/json", res.second); }
        }
        close(fd);
    }
}

// ============================ DASHBOARD (HTML/CSS/JS) ========================
const char* PAGE = R"HTML(<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Smart Parking</title><style>
:root{--bg:#F5F7FB;--side:#111827;--pri:#2563EB;--ok:#16A34A;--warn:#F59E0B;--bad:#DC2626;--card:#fff;--tx:#111827;--mut:#6B7280;--line:#E5E7EB}
*{box-sizing:border-box}body{margin:0;font:15px/1.5 "Avenir Next","Segoe UI",system-ui,sans-serif;background:var(--bg);color:var(--tx)}
button,input,select{font:inherit}[hidden]{display:none!important}
aside{position:fixed;inset:0 auto 0 0;width:220px;background:var(--side);color:#cbd5e1;padding:20px 12px;display:flex;flex-direction:column;gap:4px}
aside h1{font-size:18px;color:#fff;margin:0 8px 18px}aside h1 b{color:#60A5FA}
aside a{display:block;padding:10px 12px;border-radius:8px;cursor:pointer;color:inherit;transition:background .15s}
aside a:hover{background:#1f2937}aside a.on{background:var(--pri);color:#fff}aside a:focus-visible,button:focus-visible,input:focus-visible,select:focus-visible{outline:2px solid #93C5FD;outline-offset:2px}
.out{margin-top:auto}main{margin-left:220px;padding:24px 28px}
header{display:flex;justify-content:space-between;align-items:center;margin-bottom:20px}header h2{margin:0;font-size:24px}
.grid{display:grid;gap:16px;grid-template-columns:repeat(auto-fit,minmax(170px,1fr))}.two{grid-template-columns:repeat(auto-fit,minmax(320px,1fr));margin-top:16px}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:18px}.card h3{margin:0 0 12px;font-size:16px}
.stat .n{font-size:30px;font-weight:700}.stat span{color:var(--mut);font-size:13px}.stat.pri{border-left:4px solid var(--pri)}.stat.ok{border-left:4px solid var(--ok)}.stat.warn{border-left:4px solid var(--warn)}.stat.bad{border-left:4px solid var(--bad)}
.bar{height:12px;background:#E5E7EB;border-radius:6px;overflow:hidden;margin:6px 0 14px}.bar i{display:block;height:100%;background:var(--pri);transition:width .6s}
table{width:100%;border-collapse:collapse;font-size:14px}th,td{text-align:left;padding:9px 8px;border-bottom:1px solid var(--line)}th{color:var(--mut);font-weight:600}
.wrap{overflow-x:auto}.tag{padding:2px 9px;border-radius:99px;font-size:12px;font-weight:600}.t-ok{background:#DCFCE7;color:#166534}.t-warn{background:#FEF3C7;color:#92400E}.t-bad{background:#FEE2E2;color:#991B1B}
form{display:grid;gap:10px;grid-template-columns:repeat(auto-fit,minmax(170px,1fr));align-items:end}label{font-size:13px;color:var(--mut);display:grid;gap:4px}
input,select{padding:9px 10px;border:1px solid #D1D5DB;border-radius:8px;background:#fff;width:100%}
.btn{background:var(--pri);color:#fff;border:0;border-radius:8px;padding:10px 16px;cursor:pointer;font-weight:600;transition:filter .15s}.btn:hover{filter:brightness(1.1)}.btn.ghost{background:#fff;color:var(--tx);border:1px solid #D1D5DB}.btn.sm{padding:5px 10px;font-size:13px}
.slots{display:grid;gap:12px;grid-template-columns:repeat(auto-fill,minmax(110px,1fr));margin-top:14px}
.slot{border-radius:10px;padding:12px;text-align:center;border:2px solid;font-weight:700}.slot small{display:block;font-weight:500;color:var(--mut)}.free{border-color:var(--ok);background:#F0FDF4;color:#166534}.busy{border-color:var(--bad);background:#FEF2F2;color:#991B1B}
.receipt{margin-top:16px;border:2px dashed #9CA3AF;border-radius:10px;padding:16px;background:#fff;max-width:420px}.receipt div{display:flex;justify-content:space-between;padding:3px 0}
#toast{position:fixed;right:20px;bottom:20px;display:grid;gap:8px;z-index:9}#toast div{padding:12px 16px;border-radius:8px;color:#fff;animation:in .25s}@keyframes in{from{transform:translateX(30px);opacity:0}}
#login{position:fixed;inset:0;background:var(--side);display:grid;place-items:center;z-index:5}#login .card{width:min(380px,92vw)}#login h1{margin:0 0 4px}#login form{grid-template-columns:1fr}
.pw{position:relative}.pw button{position:absolute;right:6px;top:4px;background:none;border:0;color:var(--pri);cursor:pointer}
.menu{display:none}@media(max-width:800px){aside{position:static;width:auto;flex-direction:row;flex-wrap:wrap}main{margin:0;padding:16px}.out{margin:0}aside h1{width:100%}}
@media(prefers-reduced-motion:reduce){*{animation:none!important;transition:none!important}}
</style></head><body>
<div id="login"><div class="card"><h1>Smart Parking</h1><p style="color:#6B7280;margin-top:0">Sign in to manage the parking lot.</p>
<form id="lf"><label>Username<input id="lu" value="admin" autocomplete="username"></label>
<label>Password<span class="pw"><input id="lp" type="password" value="admin123" autocomplete="current-password"><button type="button" id="eye">Show</button></span></label>
<button class="btn">Sign in</button></form></div></div>
<aside><h1>Smart <b>Parking</b></h1>
<a id="n-dashboard">Dashboard</a><a id="n-slots">Parking slots</a><a id="n-vehicles">Vehicles</a><a id="n-entry">Entry and exit</a><a id="n-history">History</a><a id="n-payments">Payments</a><a id="n-reports">Reports</a><a id="n-settings">Settings</a><a class="out" id="logout">Log out</a></aside>
<main><header><h2 id="title">Dashboard</h2><span style="color:#6B7280" id="clock"></span></header>
<section id="p-dashboard"><div class="grid" id="stats"></div>
<div class="grid two"><div class="card"><h3>Occupancy</h3><div id="occ"></div></div><div class="card"><h3>Recent vehicle activity</h3><div class="wrap" id="recent"></div></div></div>
<div class="card" style="margin-top:16px"><h3>Recent transactions</h3><div class="wrap" id="pay5"></div><p><button class="btn" data-go="entry">Vehicle entry or exit</button> <button class="btn ghost" data-go="vehicles">Register vehicle</button></p></div></section>
<section id="p-slots" hidden><div class="card"><form><label>Status<select id="fs"><option value="">All</option><option>free</option><option>busy</option></select></label><label>Vehicle type<select id="ft"><option value="">All</option><option>Car</option><option>Bike</option></select></label></form><div class="slots" id="slotgrid"></div></div></section>
<section id="p-vehicles" hidden><div class="card"><h3>Register a vehicle</h3><form id="vf"><label>Registration no.<input id="vr" placeholder="LEA-1234" required></label><label>Owner name<input id="vo" required></label><label>Contact<input id="vc" placeholder="03001234567" required></label><label>Type<select id="vt"><option>Car</option><option>Bike</option></select></label><button class="btn">Register</button></form></div>
<div class="card" style="margin-top:16px"><h3>Registered vehicles</h3><input id="vq" placeholder="Search by number or owner" style="max-width:320px;margin-bottom:12px"><div class="wrap" id="vlist"></div></div></section>
<section id="p-entry" hidden><div class="grid two"><div class="card"><h3>Vehicle entry</h3><form id="ef"><label>Registration no.<input id="er" required></label><button class="btn">Allocate slot</button></form><div id="eout"></div></div>
<div class="card"><h3>Vehicle exit and payment</h3><form id="xf"><label>Registration no.<input id="xr" required></label><label>Payment<select id="xm"><option>Cash</option><option>Card</option></select></label><label id="cardl" hidden>Card number (simulated)<input id="xc" maxlength="16"></label><label>Demo hours (optional)<input id="xh" type="number" min="0" step="0.5" placeholder="leave empty for real time"></label><button class="btn">Pay and exit</button></form><div id="xout"></div></div></div></section>
<section id="p-history" hidden><div class="card"><input id="hq" placeholder="Search by vehicle number" style="max-width:320px;margin-bottom:12px"><div class="wrap" id="hlist"></div></div></section>
<section id="p-payments" hidden><div class="card"><div class="wrap" id="plist"></div></div></section>
<section id="p-reports" hidden><div class="grid two" style="margin-top:0"><div class="card"><h3>Daily revenue</h3><div class="wrap" id="rd"></div></div><div class="card"><h3>Monthly revenue</h3><div class="wrap" id="rm"></div></div></div><div class="card" style="margin-top:16px"><h3>Vehicle statistics</h3><div id="rv"></div></div></section>
<section id="p-settings" hidden><div class="grid two" style="margin-top:0"><div class="card"><h3>Admin profile</h3><form id="sf"><label>Username<input id="su" required minlength="3" maxlength="20"></label><label>Current password<input id="sc" type="password" autocomplete="current-password" required></label><label>New password (leave empty to keep the current one)<input id="sn" type="password" autocomplete="new-password" minlength="6"></label><label>Confirm new password<input id="sn2" type="password" autocomplete="new-password"></label><button class="btn">Save changes</button></form></div>
<div class="card"><h3>System information</h3><div id="sinfo"></div></div></div></section>
</main><div id="toast"></div>
<script>
const $=s=>document.querySelector(s),h=s=>String(s).replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));
let token=sessionStorage.getItem('tk')||'';
function toast(m,ok=true){const d=document.createElement('div');d.textContent=m;d.style.background=ok?'#16A34A':'#DC2626';$('#toast').append(d);setTimeout(()=>d.remove(),3500)}
async function api(p,m='GET',b){const r=await fetch(p,{method:m,headers:{'X-Token':token,'Content-Type':'application/json'},body:b?JSON.stringify(b):undefined});
 const d=await r.json();if(r.status==401&&token&&p!='/api/login')logout();if(!r.ok)throw new Error(d.error||'Request failed');return d}
const tbl=(hd,rows)=>rows.length?`<table><tr>${hd.map(x=>`<th>${x}</th>`).join('')}</tr>${rows.map(r=>`<tr>${r.map(c=>`<td>${c}</td>`).join('')}</tr>`).join('')}</table>`:'<p style="color:#6B7280">Nothing here yet.</p>';
const tag=s=>`<span class="tag ${s=='Active'?'t-warn':'t-ok'}">${s=='Active'?'Parked':'Exited'}</span>`;
const tRows=a=>a.map(t=>[t.id,h(t.reg),t.type,t.slot,t.in,t.out,'Rs '+t.fee.toFixed(2),tag(t.status)]),tHead=['Ticket','Vehicle','Type','Slot','Entry','Exit','Charge','Status'];
const pRows=a=>a.map(p=>[p.id,p.ticket,p.method,'Rs '+p.amount.toFixed(2),p.time,h(p.ref)]),pHead=['Payment','Ticket','Method','Amount','Time','Card'];
const pages=['dashboard','slots','vehicles','entry','history','payments','reports','settings'];
const load={
 async dashboard(){const d=await api('/api/dashboard');const c=(c,n,l)=>`<div class="card stat ${c}"><div class="n">${n}</div><span>${l}</span></div>`;
  $('#stats').innerHTML=c('pri',d.total,'Total slots')+c('ok',d.available,'Available')+c('bad',d.occupied,'Occupied (parked now)')+c('pri',d.vehicles,'Registered vehicles')+c('warn','Rs '+d.revenue.toFixed(0),"Today's revenue");
  const bar=(n,o,t)=>`<b>${n}</b> ${o} of ${t} in use<div class="bar"><i style="width:${t?o/t*100:0}%"></i></div>`;$('#occ').innerHTML=bar('Cars',d.carOcc,d.carTotal)+bar('Bikes',d.bikeOcc,d.bikeTotal);
  $('#recent').innerHTML=tbl(['Vehicle','Slot','Entry','Status'],d.recent.map(t=>[h(t.reg),t.slot,t.in,tag(t.status)]));$('#pay5').innerHTML=tbl(pHead,pRows(d.payments))},
 async slots(){const s=await api('/api/slots');const st=$('#fs').value,ty=$('#ft').value;
  $('#slotgrid').innerHTML=s.filter(x=>(!ty||x.type==ty)&&(!st||(st=='busy')==x.occupied)).map(x=>`<div class="slot ${x.occupied?'busy':'free'}">${x.id}<small>${x.occupied?h(x.reg):x.type+' · free'}</small></div>`).join('')},
 async vehicles(){const v=await api('/api/vehicles?q='+encodeURIComponent($('#vq').value));
  $('#vlist').innerHTML=tbl(['Number','Owner','Contact','Type','Slot','Entry',''],v.map(x=>[h(x.reg),h(x.owner),h(x.contact),x.type,x.slot,x.entry,`<button class="btn ghost sm" data-edit="${h(x.reg)}|${h(x.owner)}|${h(x.contact)}">Edit</button>`]))},
 async history(){$('#hlist').innerHTML=tbl(tHead,tRows(await api('/api/history?q='+encodeURIComponent($('#hq').value))))},
 async payments(){$('#plist').innerHTML=tbl(pHead,pRows(await api('/api/payments')))},
 async settings(){const s=await api('/api/settings');$('#su').value=s.username;
  $('#sinfo').innerHTML=`Role: <b>${h(s.role)}</b><br>Car rate: <b>Rs ${s.carRate.toFixed(0)}</b> per hour<br>Bike rate: <b>Rs ${s.bikeRate.toFixed(0)}</b> per hour<br>Car slots: <b>${s.carSlots}</b> &nbsp; Bike slots: <b>${s.bikeSlots}</b><br>Storage: <b>data/*.txt</b> files<p style="color:#6B7280">Rates and slot counts are set at the top of parking.cpp.</p>`},
 async reports(){const r=await api('/api/reports'),f=a=>tbl(['Period','Transactions','Revenue'],a.map(x=>[x.period,x.count,'Rs '+x.revenue.toFixed(2)]));
  $('#rd').innerHTML=f(r.daily);$('#rm').innerHTML=f(r.monthly);$('#rv').innerHTML=`Cars registered: <b>${r.cars}</b> &nbsp; Bikes registered: <b>${r.bikes}</b>`}};
async function show(p){pages.forEach(x=>{$('#p-'+x).hidden=x!=p;$('#n-'+x).classList.toggle('on',x==p)});$('#title').textContent=$('#n-'+p).textContent;
 try{if(load[p])await load[p]()}catch(e){toast(e.message,false)}}
pages.forEach(p=>$('#n-'+p).onclick=()=>show(p));document.querySelectorAll('[data-go]').forEach(b=>b.onclick=()=>show(b.dataset.go));
function enter(){$('#login').hidden=!!token?true:false;if(token)show('dashboard')}
function logout(){token='';sessionStorage.removeItem('tk');$('#login').hidden=false}
$('#logout').onclick=logout;$('#eye').onclick=()=>{const p=$('#lp');p.type=p.type=='password'?'text':'password';$('#eye').textContent=p.type=='password'?'Show':'Hide'};
$('#lf').onsubmit=async e=>{e.preventDefault();if(!$('#lu').value.trim()||!$('#lp').value){return toast('Enter username and password',false)}
 try{const d=await api('/api/login','POST',{username:$('#lu').value.trim(),password:$('#lp').value});token=d.token;sessionStorage.setItem('tk',token);toast('Welcome, '+d.role);enter()}catch(x){toast(x.message,false)}};
$('#fs').onchange=$('#ft').onchange=()=>load.slots();$('#vq').oninput=()=>load.vehicles().catch(()=>{});$('#hq').oninput=()=>load.history().catch(()=>{});
$('#vf').onsubmit=async e=>{e.preventDefault();try{await api('/api/vehicles','POST',{reg:$('#vr').value,owner:$('#vo').value,contact:$('#vc').value,type:$('#vt').value});toast('Vehicle registered');e.target.reset();load.vehicles()}catch(x){toast(x.message,false)}};
$('#vlist').onclick=async e=>{const b=e.target.closest('[data-edit]');if(!b)return;const[r,o,c]=b.dataset.edit.split('|');const no=prompt('Owner name',o);if(no===null)return;const nc=prompt('Contact number',c);if(nc===null)return;
 try{await api('/api/vehicles','PUT',{reg:r,owner:no,contact:nc});toast('Vehicle updated');load.vehicles()}catch(x){toast(x.message,false)}};
$('#ef').onsubmit=async e=>{e.preventDefault();try{const t=await api('/api/entry','POST',{reg:$('#er').value});toast('Slot '+t.slot+' allocated');$('#eout').innerHTML=`<div class="receipt"><div><b>Entry ticket #${t.id}</b></div><div>Vehicle<span>${h(t.reg)}</span></div><div>Slot<span>${t.slot}</span></div><div>Entry time<span>${t.in}</span></div></div>`;e.target.reset()}catch(x){toast(x.message,false)}};
$('#xm').onchange=()=>$('#cardl').hidden=$('#xm').value!='Card';
$('#xf').onsubmit=async e=>{e.preventDefault();try{const b={reg:$('#xr').value,method:$('#xm').value,card:$('#xc').value};if($('#xh').value)b.demoHours=$('#xh').value;const d=await api('/api/exit','POST',b);toast('Payment received');
 $('#xout').innerHTML=`<div class="receipt"><div><b>Receipt #${d.payment.id}</b><span>${d.payment.time}</span></div><div>Vehicle<span>${h(d.ticket.reg)} (${d.ticket.type})</span></div><div>Owner<span>${h(d.owner)}</span></div><div>Slot<span>${d.ticket.slot}</span></div><div>Entry<span>${d.ticket.in}</span></div><div>Exit<span>${d.ticket.out}</span></div><div>Billed<span>${d.hours} h × Rs ${d.rate.toFixed(0)}</span></div><div><b>Total (${d.payment.method})</b><b>Rs ${d.payment.amount.toFixed(2)}</b></div></div>`;e.target.reset()}catch(x){toast(x.message,false)}};
$('#sf').onsubmit=async e=>{e.preventDefault();const u=$('#su').value.trim(),n=$('#sn').value;
 if(n!==$('#sn2').value)return toast('The new passwords do not match',false);
 try{await api('/api/settings','POST',{username:u,currentPassword:$('#sc').value,newPassword:n});e.target.reset();logout();$('#lu').value=u;$('#lp').value='';toast('Saved. Sign in with your new details')}catch(x){toast(x.message,false)}};
setInterval(()=>$('#clock').textContent=new Date().toLocaleString(),1000);enter();
</script></body></html>)HTML";
