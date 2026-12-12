# Windows links the system ODBC driver manager (odbc32). On Linux the module
# needs unixODBC, and at run time a SQL Server driver registered with it
# (Microsoft's msodbcsql18); without unixODBC the module is left out, the way
# CheckMySQL is without MariaDB Connector/C.
if(WIN32)
    set(BUILD_MODULE 1)
elseif(APPLE)
    # Not tried there yet: left out rather than built by whatever driver
    # manager Homebrew happens to have installed.
    set(BUILD_MODULE_SKIP_REASON "Not supported on macOS")
else()
    find_package(ODBC)
    if(ODBC_FOUND)
        set(BUILD_MODULE 1)
    else()
        set(BUILD_MODULE_SKIP_REASON
            "unixODBC not found (install unixodbc-dev / unixODBC-devel)"
        )
    endif()
endif()
