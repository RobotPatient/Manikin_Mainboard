# Getting started

This is a step-by-step guide on how to import this project using zephyr-ide plugin.

## Step 1: Click on Zephyr IDE Configuration within the Zephyr IDE tab

![alt text](<assets/step_1_zephyr_ide_config.png>)


## Step 2: Head to workspace
![alt text](<assets/step_2_select_workspace.png>)

## Step 3: Click on option: Initialize current directory
![alt text](<assets/step_3_initalize_workspace.png>)

## Step 4: Select use .west folder
![alt text](<assets/step_4_use_west_folder.png>)

This will pick up the already existing config inside the .west folder and use the west-manifest inside west-manifest folder.

Note! This will retrieve the full-zephyr tree for the hal_nxp and ble modules.

## Step 5: add project to the projects pane
![alt text](assets/step_5_add_projects.png)

Add the root of the project directory, like you normally would do.

## Step 6: Add build -> RW612 target
![alt text](<assets/step_6_board_picker_zephyr_dir.png>)
![alt text](<assets/step_7_select_rw612.png>)

## Step 7: Download binary blobs for BLE and WiFi
![west blobs fetch hal_nxp in west-sourced terminal](assets/step_8_west_blobs_fetch.png)


## How it actually works?

Inside the .west folder is a small configuration that tells west to use the west-manifest to get all libraries and components for this project:

```toml
[manifest]
path = west-manifest
file = west.yml

[zephyr]
base = external/zephyr
```

As you can see it also tells where to find the zephyr base directory when fully retrieved using west update.

After this is sourced by zephyr-ide plugin it looks at our west-manifest/west.yml file:

```yaml
manifest:
  remotes:
  - name: zephyrproject
    url-base: https://github.com/zephyrproject-rtos
  - name: manikin
    url-base: https://github.com/RobotPatient

  projects:
  - name: zephyr
    repo-path: zephyr
    remote: zephyrproject
    revision: main
    clone-depth: 1
    import:
      path-prefix: external
      name-allowlist:
      - cmsis_6
      - picolibc
      - segger
      - mcuboot
      - mbedtls
      - crypto
      - libmetal
      - littlefs
      - net-tools
      - tinycrypt
      - zcbor
      - zscilib
      - hal_nxp

  - name: Manikin_Software_Libraries_V3
    remote: manikin
    revision: dev
    path: external/manikin_software_libraries_v3

```

This lists all main and subcomponents needed to build this library and west fungates as a package manager which retrieves this list. There are two main components: Zephyr, which contains our RTOS, Driver and many subcomponents such as picolibc, crypto, mcuboot, etc. 

But also Manikin_software_libraries_v3 which is a custom module written by us, containing our custom sensor drivers for the vl6180x, vl53l4cd, etc. 

But how does west know where to fetch them from?

Well, from the remotes tag, which defines the remotes used by the Manikin_Software_Libraries_v3 and Zephyr by giving it's base-url. Base-url is not the full url, but the url of the organisation or user hosting the component.

That means that if the full-url is: https://github.com/RobotPatient/Manikin_Software_Libraries_V3

The base-url will be: **https://github.com/RobotPatient**

And the component name has to exactly match the repo name, in this case: **Manikin_Software_Libraries_V3**

Sometimes we want to pin such module on specific branch, commit or tag, for reasons. Which we also do with our Manikin_Software_Libraries_V3 module. By setting **revision: dev**.

Last but not least the path property of component specifies where to store the module physically relative to the root of the project. When having many submodules like zephyr, we can set a prefix, which west will automatically prepend before module_name.

Okay not completely last, but still it might be a bit vague, why remote is called manikin or zephyrproject. Well these are non-critical internal self-made-up shortnames to later specify/declare under the remotes tag.  

