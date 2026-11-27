/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 * SPDX-License-Identifier: MIT
 * See LICENSE in the repository root for the full license text.
 */

#ifndef H_FEAAST_STATEMENT
#define H_FEAAST_STATEMENT

namespace feayy {

	class Visitor;


	class Statement {
	public:
		virtual void accept(Visitor&) = 0;
		virtual ~Statement() {}
	};

	class LookupStatement : public Statement {
	public:
		void accept(Visitor&) override;
	};

	// A parsed declaration consumed directly from FeaContext.  It has no
	// OpenType visitor behavior and therefore cannot become a GSUB/GPOS table.
	class DeclarativeStatement : public Statement {
	public:
		void accept(Visitor&) override {}
	};
}
#endif // H_FEAAST_STATEMENT
