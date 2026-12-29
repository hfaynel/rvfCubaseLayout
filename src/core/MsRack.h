#pragma once
// M/S Inserts : traitement Mid / Side d'une piste dans un insert, construit avec un FX Container de
// REAPER 7 (pas de JSFX « maison » : l'encodeur et le décodeur sont ceux livrés avec REAPER,
// « JS: Mid/Side Encoder / Decoder » de Cockos, dans Effects/utility).
//
//   Container « M/S Inserts » (2 canaux)
//     0  Mid/Side Encoder    L, R   -> Mid (canal 1), Side (canal 2)
//     1  Container « Mid »   entrées 1+2 <- canal 1, sortie 1 -> canal 1 (canal 2 traverse)
//     2  Container « Side »  entrées 1+2 <- canal 2, sortie 1 -> canal 2 (canal 1 traverse)
//     3  Mid/Side Decoder    Mid, Side -> L, R
//
// Dans chaque voie, les plugins reçoivent le même signal sur leurs deux entrées (stéréo ordinaire) :
// on y insère n'importe quel plugin sans toucher au pin connector.
#include "core/ReaperApi.h"

#include <string>
#include <vector>

namespace rvf::msrack {

// Une voie (0 = Mid, 1 = Side) : adresse du container de la voie et ses plugins (adresses REAPER
// « 0x2000000 + ... », valables tant que la chaîne ne change pas)
struct Lane
{
    int addr = -1;
    std::vector<int>         fx;
    std::vector<std::string> names;
    std::vector<std::string> guids;
};

struct Info
{
    bool rack = false;
    Lane lane[2];
};

// Insère un M/S Inserts dans un slot d'insert libre. Renvoie son indice dans la chaîne, ou -1.
int Insert(MediaTrack* tr, int slot);

// Le plugin d'indice fx (chaîne principale) est-il un M/S Inserts ? Si oui, ses deux voies.
Info Read(MediaTrack* tr, int fx);

// Indice (chaîne principale) du plugin de GUID donné, ou -1
int FindByGuid(MediaTrack* tr, const std::string& guid);

// Adresse du i-ème plugin d'une voie du rack de GUID donné, ou -1 (relu à chaque appel)
int LaneFx(MediaTrack* tr, const std::string& rackGuid, int lane, int i);

// Adresse du container d'une voie, ou -1
int LaneAddr(MediaTrack* tr, const std::string& rackGuid, int lane);

// Ajoute un plugin à la fin d'une voie. Renvoie son adresse, ou -1.
int AddToLane(MediaTrack* tr, const std::string& rackGuid, int lane, const char* fxName, const char* fxIdent);

// Glisser-déposer dans les voies : déplace un plugin à la position dstIdx d'une voie (dstIdx = nombre
// de plugins de la voie : à la fin), ou intervertit deux plugins (même voie ou l'une à l'autre)
bool Move(MediaTrack* tr, const std::string& rackGuid, int srcLane, int srcIdx, int dstLane, int dstIdx);
bool Swap(MediaTrack* tr, const std::string& rackGuid, int laneA, int idxA, int laneB, int idxB);

} // namespace rvf::msrack
