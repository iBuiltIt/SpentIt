#include "update_controller.hpp"

// Keep the QML interface without linking GitHub checks or installer handoff.
// Do not read or change update choices made in another installation.
UpdateController::UpdateController(QObject* parent) : QObject(parent), checkEnabled_(false) {}
UpdateController::~UpdateController() = default;
bool UpdateController::available() const { return false; }
void UpdateController::setCheckEnabled(bool) {}
void UpdateController::checkAutomatically() {}
void UpdateController::checkNow() {}
void UpdateController::skipThisVersion() {}
void UpdateController::stopChecking() {}
void UpdateController::install() {}
void UpdateController::cancelDownload() {}
bool UpdateController::handOff() { return false; }
