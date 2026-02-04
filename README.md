# Linux Kernel Block Abstraction Module Using IOCTL

## Project Overview
This project implements a Linux kernel module that enables user space programs to directly access a USB storage device using the Linux block abstraction. The module provides controlled read and write access to storage blocks through IOCTL commands, allowing fine grained manipulation of block level data.

The kernel module serves as an interface between user space and the Linux block layer. It translates user requests into block I O operations using the BIO framework, abstracting device specific details and supporting variable sized operations at arbitrary offsets.

This project demonstrates advanced operating systems concepts including kernel and user space interaction, block device management, and low level I O handling inside the Linux kernel.

## Problem Addressed
Under normal conditions, user programs interact with storage through filesystems. However, certain system utilities such as disk formatting tools and raw device utilities require direct access to storage blocks.

This project addresses that need by exposing block level read and write operations to user space through a kernel module, while still relying on the Linux block abstraction to safely manage different storage device behaviors.

## Key Features
- Linux kernel module written in C
- Direct block level access to a USB storage device
- User space communication via IOCTL interface
- Support for read and write operations
- Support for variable block sizes
- Offset based and sequential access support
- Uses Linux BIO framework for block I O
- Safe translation of user requests into kernel operations

## Design Overview

### Kernel and User Space Interaction
User space programs communicate with the kernel module using IOCTL calls. Each IOCTL request includes parameters such as buffer address, operation size, and optional offset. These parameters are validated and copied safely into kernel space before any block operation is performed.

### Block Abstraction and BIO Usage
The module uses the Linux block abstraction to interact with the USB storage device. BIO structures are allocated to represent block I O requests. Requests larger than the supported block size are internally split into fixed size block operations to comply with block layer constraints and ensure correct data transfer.

### Offset Management
The module maintains an internal current offset that tracks sequential read and write operations. IOCTL commands are provided to either use the current offset or explicitly specify an offset, allowing flexible access patterns.

## Supported Operations
The kernel module supports the following operations through IOCTL calls:
- Read data from the current offset
- Write data at the current offset
- Read data from a specified offset
- Write data at a specified offset

After each operation, the offset is updated appropriately to reflect the completed transfer.

## How to Build and Use the Module
The module is designed to be built on a Linux system with kernel headers installed. Testing should be performed in a virtual machine or isolated environment with a virtual USB storage device attached.

After compiling the module, it can be loaded into the kernel. User space test programs can then issue IOCTL commands to perform block level read and write operations. Kernel logs can be monitored to observe request handling and debug behavior.

Once testing is complete, the module can be safely unloaded.

## Testing Environment
This project was tested using a virtual USB storage device configured within a Linux virtual machine. Automated test programs were used to validate correct behavior across different operation sizes, offsets, and access patterns. Kernel logging was used extensively to verify correctness and debug edge cases.

## Limitations and Safety Notes
This module provides raw access to storage blocks and bypasses filesystem protections. It must not be used on production systems. All testing should be performed on disposable or virtual storage devices to prevent data loss.

## Skills Demonstrated
- Linux kernel programming
- Block device and storage internals
- Kernel and user space communication
- IOCTL interface design
- BIO based block I O handling
- Offset management and data consistency
- Systems level debugging

## What This Project Demonstrates
This project demonstrates the ability to work with low level Linux kernel subsystems and design safe interfaces between user space and kernel space. It highlights practical experience with storage systems, block abstraction, and kernel I O mechanisms, which are essential skills for systems and infrastructure focused software engineering roles.
