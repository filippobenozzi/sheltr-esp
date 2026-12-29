// Prova sul computer dei comandi del portale: piu' trame in un messaggio, risposte e rifiuti.

#include <cstdio>
#include <string>
#include <vector>

#include "cloud_orders.h"

using namespace orders;

static int failures = 0;

static void check(const char *what, bool ok) {
  printf("%s %s\n", ok ? "  ok    " : "  ERRORE", what);
  if (!ok) failures++;
}

static Frame frame(uint8_t address, uint8_t command, uint8_t g1 = 0) {
  Frame out{};
  out[0] = 0x49;
  out[1] = address;
  out[2] = command;
  out[3] = g1;
  out[13] = 0x46;
  return out;
}

static std::string hex(const Frame &value, const char *separator = " ", const char *end = "\r\n") {
  std::string text;
  char byte[4];
  for (size_t i = 0; i < value.size(); i++) {
    snprintf(byte, sizeof(byte), "%02X", value[i]);
    text += (i ? separator : "") + std::string(byte);
  }
  return text + end;
}

static std::vector<Frame> parse(const std::string &text) {
  return extract(reinterpret_cast<const uint8_t *>(text.data()), text.size());
}

int main() {
  const Frame on = frame(201, 0x51, 0x41);
  const Frame poll = frame(201, 0x40);
  const Frame other = frame(251, 0x5A, 21);

  check("una trama", parse(hex(on)) == std::vector<Frame>{on});
  check("comando e polling insieme", parse(hex(on) + hex(poll)) == std::vector<Frame>({on, poll}));
  check("senza spazi", parse(hex(on, "", "") + hex(poll, "", "")) == std::vector<Frame>({on, poll}));
  std::string binary(on.begin(), on.end());
  binary.append(other.begin(), other.end());
  check("binarie", parse(binary) == std::vector<Frame>({on, other}));
  check("testo qualsiasi", parse("ciao").empty() && parse("").empty() && parse("49").empty());
  std::string many;
  for (int i = 0; i < 100; i++) many += hex(on);
  check("troppe: ci si ferma", parse(many).size() == MAX_FRAMES);

  // Tutto bene: il comando ripetuto e lo stato, nell'ordine.
  std::vector<bool> agains;
  const auto echo = [&agains](const Frame &sent, bool again) {
    agains.push_back(again);
    Reply reply;
    reply.ok = reply.answered = true;
    reply.frame = sent;
    return reply;
  };
  Outcome outcome = run({on, poll}, echo);
  check("comando riuscito", outcome.replies == std::vector<Frame>({on, poll}) && outcome.refusals.empty());
  check("si puo' riprovare", agains == std::vector<bool>({true, true}));

  // Presa senza corrente: un rifiuto solo, col motivo del comando.
  agains.clear();
  const auto dead = [&agains](const Frame &sent, bool again) {
    agains.push_back(again);
    Reply reply;
    reply.error = sent[2] == 0x40 ? "lettura" : "non raggiungibile";
    return reply;
  };
  outcome = run({on, poll}, dead);
  check("non raggiungibile", outcome.replies.empty() && outcome.refusals.size() == 1 &&
        outcome.refusals[0].address == 201 && outcome.refusals[0].command == 0x51 &&
        !outcome.refusals[0].reachable && outcome.refusals[0].error == "non raggiungibile");
  check("dopo un silenzio una prova sola", agains == std::vector<bool>({true, false}));
  outcome = run({poll, on}, dead);
  check("conta il comando, non la lettura", outcome.refusals.size() == 1 && outcome.refusals[0].command == 0x51 &&
        outcome.refusals[0].error == "non raggiungibile");
  outcome = run({poll}, dead);
  check("solo lettura", outcome.refusals.size() == 1 && outcome.refusals[0].command == 0x40);

  // Il comando e' rifiutato ma il dispositivo c'e'; l'altro indirizzo non c'entra.
  const auto refuses = [](const Frame &sent, bool) {
    Reply reply;
    reply.ok = reply.answered = sent[1] != 201 || sent[2] == 0x40;
    reply.frame = sent;
    if (!reply.ok) reply.error = "non accettato";
    return reply;
  };
  outcome = run({on, other, poll}, refuses);
  check("raggiungibile ma rifiutato", outcome.refusals.size() == 1 && outcome.refusals[0].reachable &&
        outcome.replies == std::vector<Frame>({other, poll}));

  // Commuta senza risposta: riuscito, ma niente da raccontare.
  const auto silent = [](const Frame &, bool) {
    Reply reply;
    reply.ok = true;
    return reply;
  };
  outcome = run({on}, silent);
  check("comando senza risposta", outcome.replies.empty() && outcome.refusals.empty());

  printf("%s\n", failures == 0 ? "tutto bene" : "ci sono errori");
  return failures == 0 ? 0 : 1;
}
