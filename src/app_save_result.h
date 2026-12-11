#pragma once

namespace app_save {
  enum class result { success, write_failed, refresh_failed };

  // No retries: after a failed write the destination may be partial; after a
  // failed refresh only the initial write is known to have completed. Existing
  // reload/migration code may itself write again and leave a partial file.
  template<class Write, class Refresh>
  result persist_and_refresh(Write write, Refresh refresh) {
    try {
      if (write() != 0) {
        return result::write_failed;
      }
    } catch (...) {
      return result::write_failed;
    }
    try {
      return refresh() ? result::success : result::refresh_failed;
    } catch (...) {
      return result::refresh_failed;
    }
  }

  inline const char *error_message(result value) {
    return value == result::refresh_failed ?
      "The initial application settings write completed, but reload or migration failed. Check the saved file before retrying." :
      "Could not complete the application settings write. Check the saved file before retrying.";
  }
}
