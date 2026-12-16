;;; SPDX-FileCopyrightText: © 2022-2024 Alexandros Theodotou <alex@zrythm.org>
;;; SPDX-License-Identifier: LicenseRef-ZrythmLicense
;;;
;;; Generate appdata.xml
;;;
;;; Usage: gen-appdata-xml [OUTPUT-FILE]

(add-to-load-path "@SCRIPTS_DIR@")

(define-module (gen-gtk-resources-xml)
  #:use-module (guile-utils)
  #:use-module (ice-9 format)
  #:use-module (ice-9 match)
  #:use-module (ice-9 ftw)
  #:use-module (srfi srfi-1)
  #:use-module (sxml simple))

;; Returns a <ul> of changelog entries for the given
;; title (Added/Fixed/etc.) and given changelog info
;; for a single release
(define (get-list-for-changelog-group
          changelog-nfo title)
  (let*
    ((last-title ""))
    (fold
      (lambda (x accumulator)
        (if (string-contains x "###")
          (begin
            (set!
              last-title
              (string-replace-substring
                x "### " ""))
            accumulator)
          (if (string=? last-title title)
            (let*
              ((line
                 (string-replace-substring
                   x "- " "")))
              (if (> (string-length line) 0)
                (append accumulator `((li ,line)))
                accumulator))
            accumulator)))
      '()
      (string-split-substring changelog-nfo "\n"))))

;; Returns a list of the last 4 releases
(define (get-releases)
  (let*
    ((changelog
       (file-to-string
         (join-path
           '("@MESON_SOURCE_ROOT@"
             "CHANGELOG.md"))))
     (changelog-list
       (cdr (string-split-substring changelog "## [")))
     (releases-list `()))
    (for-each
      (lambda (x)
        (let*
          ((ver (car (string-split-substring x "]")))
           (str-from-date
             (car
               (cdr
                 (string-split-substring x " - "))))
           (date (car (string-split-substring str-from-date "\n")))
           (changelog-nfo
             (string-join
               (cdr (string-split-substring x "\n"))
               "\n")))
          (set!
            releases-list
            (append
              releases-list
              `((release
                  (@ (date ,date)
                     (version ,ver)
                     (type "development"))
                  (url
                    ,(string-append
                       "@RELEASE_TAG_BASE_URL@/v" ver))
                  (description
                    ,(fold
                      (lambda (x accumulator)
                        (if
                          (string-contains x "###")
                          (let*
                            ((title
                               (string-replace-substring
                                 x "### " "")))
                            (append
                              accumulator
                              `((p
                                  ,(string-append
                                     title ":"))
                                (ul
                                  ,@(get-list-for-changelog-group
                                      changelog-nfo
                                      title)))))
                          accumulator))
                      '()
                      (string-split-substring changelog-nfo "\n")))))))))
      changelog-list)
    (list-head releases-list 4)))

#!
Args:
1: output file
2: app ID
!#
(define (main . args)

  ;; verify number of args
  (unless (eq? (length args) 3)
    (display "Need 2 arguments")
    (newline)
    (exit -1))

  ;; get args
  (match args
    ((this-program output-file app-id)

     (with-output-to-file output-file
       (lambda ()

           ;; write XML
           (sxml->xml
            `(*TOP*
               (*PI*
                 xml
                 "version=\"1.0\" encoding=\"UTF-8\"")
               ;; TODO insert: Copyright 2022 Alexandros Theodotou
               (component
                 (@ (type "desktop-application"))
                 (id ,app-id)
                 ;; The tag 'metadata_license' means
                 ;; the licence of this file, not the
                 ;;whole product
                 (metadata_license "CC0-1.0")
                 (project_license  "AGPL-3.0-or-later")
                 (name "Katnista")
                 (developer_name
                   "LibreLass")
                 (summary "Linux digital audio workstation")
                 (description
                   (p "Katnista is a Linux x86-64 digital audio workstation
derived from Zrythm v1.0.0 (AGPL-3.0-or-later) and Carla, featuring
streamlined editing workflows, flexible automation, mixing, chord
assistance, and native Linux audio plugin hosting."))
                 (categories
                   (category "AudioVideo")
                   (category "Audio"))
                 (url
                   (@ (type "homepage"))
                   "@HOMEPAGE_URL@")
                 (url
                   (@ (type "bugtracker"))
                   "@BUG_REPORT_URL@")
                 (url
                   (@ (type "vcs-browser"))
                   "@MAIN_REPO_URL@")
                 (launchable
                   (@ (type "desktop-id"))
                   ,(string-append app-id
                                   ".desktop"))
                 (keywords
                   (keyword "Katnista")
                   (keyword "DAW"))
                 (kudos
                   (kudo "HiDpiIcon")
                   (kudo "ModernToolkit"))
                 (project_group "Katnista")
                 (translation
                   (@ (type "gettext"))
                   "zrythm")
                 (provides
                   (binary "katnista"))
                 (branding
                   (color
                     (@ (type "primary")
                        (scheme_preference "light"))
                     "#89b4fa")
                   (color
                     (@ (type "primary")
                        (scheme_preference "dark"))
                     "#1e1e2e"))

                 (releases
                   ,@(get-releases))

                 (content_rating
                   (@ (type "oars-1.1")))))))))))

(apply main (program-arguments))
