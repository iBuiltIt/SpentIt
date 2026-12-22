#pragma once

class QSettings;

enum class StoreConsent { granted, declined, unavailable, saveFailed, packageChecked };

// Run before constructing the document workflow. Package checks only load the
// offline screen and never read or grant consent.
StoreConsent requestStoreConsent(QSettings& settings, bool packageCheck = false);
