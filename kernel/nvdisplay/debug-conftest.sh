#!/bin/sh
# orin-lineage debug (not installed by default): make a copy of kernel-open/conftest.sh that logs every compile
# (command + compiler output) to $2. usage: debug-conftest.sh <conftest.sh> <log> > <copy>
sed "s|^    \$CC \$CFLAGS -c conftest\$\$.c > /dev/null 2>&1|    echo \"== \$CC \$CFLAGS\" >> $2; \$CC \$CFLAGS -c conftest\$\$.c >> $2 2>\&1|" "$1"
