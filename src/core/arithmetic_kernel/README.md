# Purpose:

This directory contains various bit manipulation tricks designed to bypass GMP operations with faster more specialised arithmetic. E.g., Montgomery modular multiplication for particular fixed width multi-precision integers. 

Note, this has minimal impact on the actual main method, and is used purely to speed up the lower level common operations (should be replaced for the project at hand).

